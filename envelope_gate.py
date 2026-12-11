#!/usr/bin/env python3
"""
Envelope Gate - inverted envelope-controlled gating on a Karplus-Strong guitar.

    pip install -r requirements.txt
    python envelope_gate.py

Signal chain
    Control: clean guitar -> envelope follower -> f = map(env) -> square oscillator
    Audio:   clean guitar -> distortion -> x gate -> output

Inverted mode (default): a hard pick gives a high envelope and slow chopping.
As the note decays the envelope falls and the gate speeds up into audio-rate
(ring-mod-like) metallic modulation.

Keys: SPACE pluck | 1/2/3 note/power/chug | LEFT/RIGHT root | I invert
      D dist bypass | G gate bypass | L loop | P next preset | ESC quit
Mouse: drag sliders, right-click resets, wheel = fine adjust.
       Mapping plot: drag up/down = curvature, wheel = lin/exp blend.
"""
import math
import sys
import time

import numpy as np
import pygame
from scipy.signal import butter, lfilter

try:
    import sounddevice as sd
    SD_ERR = None
except Exception as exc:  # PortAudio missing, etc.
    sd, SD_ERR = None, str(exc)

SR = 44100
BLOCK = 512          # audio block size (frames)
LATENCY = "low"      # try "high" or e.g. 0.05 if you hear dropouts
CTRL = 16            # envelope follower runs once per CTRL samples
FADE = 441           # 10 ms fade-out of a ringing voice on retrigger
HOLD_MIN, HOLD_MAX = 0.025, 0.1  # s the gate stays open on a pluck (+ 3x env attack)
SCOPE = 4096         # samples shown in the oscillator / output scopes
HIST = 360           # blocks of envelope / frequency history (~4 s)
F_AX_LO, F_AX_HI = 0.1, 1000.0

NOTE_NAMES = ["E", "F", "F#", "G", "G#", "A", "A#", "B", "C", "C#", "D", "D#"]
MODES = ["Note", "Power", "Chug"]

# Slider values per preset; sliders not listed go back to their default.
PRESETS = {
    "Default": {},
    "Growl": dict(fmin=29.71, fmax=45.9, sens=6.08, attack=6.9, release=30, blend=0.83,
                  curve=0.38, duty=0.65, depth=0.89, smooth=0.11, gain=36, tone=0.47,
                  sustain=3.6, pick=0.86, volume=0.53),
}


def root_name(i):
    return f"{NOTE_NAMES[i % 12]}{2 + (i + 4) // 12}"


def root_freq(i):
    return 82.4069 * 2 ** (i / 12)  # index 0 = low E (E2)


def map_freq(env, fmin, fmax, blend, curve, inverted):
    """Envelope (0..1) -> gate frequency. blend: 0 = linear, 1 = exponential."""
    u = np.clip(1.0 - env if inverted else env, 0.0, 1.0) ** curve
    f_exp = fmin * (fmax / fmin) ** u
    f_lin = fmin + (fmax - fmin) * u
    return f_lin + blend * (f_exp - f_lin)


# --------------------------------------------------------------------------
# Karplus-Strong guitar
# --------------------------------------------------------------------------
def ks_string(f0, dur, t60, bright, rng):
    """One plucked string. The delay line is processed one period at a time,
    so every step is a vectorised numpy operation (y[n] depends only on
    y[n-N] and y[n-N-1], which lie in the previous period)."""
    total = int(dur * SR)
    n = max(2, int(round(SR / f0 - 0.5)))      # averaging filter adds 0.5 sample
    g = 10 ** (-3.0 / (t60 * f0))               # loss per period -> T60
    a = 1.0 - bright                            # pick brightness: one-pole LP on noise
    exc = lfilter([1 - a], [1, -a], rng.uniform(-1, 1, n))
    exc -= exc.mean()
    pre = n + 1
    buf = np.zeros(pre + total)
    m = min(n, total)
    buf[pre:pre + m] = exc[:m]
    h = 0.5 * g
    for s in range(pre, pre + total, n):
        e = min(s + n, pre + total)
        buf[s:e] += h * (buf[s - n:e - n] + buf[s - n - 1:e - n - 1])
    return buf[pre:]


def normalize(y, amp):
    return y * (0.9 * amp / max(np.abs(y).max(), 1e-9))


def render(mode, root, sustain, pick, rng):
    """Render a whole pluck / pattern. Peak level follows picking strength, so
    the envelope follower sees how hard the string was hit."""
    f = root_freq(root)
    bright = 0.25 + 0.7 * pick
    if mode == 2:  # palm-muted chugs: 8 eighths at 150 BPM
        step = int(0.2 * SR)
        accents = [1.0, 0.65, 0.7, 0.85, 1.0, 0.65, 0.7, 0.85]
        y = np.zeros(step * len(accents))
        for k, acc in enumerate(accents):
            c = sum(ks_string(f * r, 0.3, 0.16, bright * 0.45, rng)
                    for r in (1.0, 1.4983))
            c = normalize(c, pick * acc)
            c[-200:] *= np.linspace(1, 0, 200)
            o = k * step
            seg = min(len(c), len(y) - o)
            y[o:o + seg] += c[:seg]
        return y.astype(np.float32)
    dur = float(np.clip(sustain * 1.1, 0.6, 10.0))
    if mode == 0:  # single sustained note
        y = ks_string(f, dur, sustain, bright, rng)
    else:          # power chord: root, fifth, octave, slightly strummed
        y = np.zeros(int(dur * SR))
        for i, semi in enumerate((0, 7, 12)):
            s = ks_string(f * 2 ** (semi / 12), dur, sustain * (1 - 0.1 * i), bright, rng)
            o = i * int(0.012 * SR)
            y[o:] += s[:len(y) - o]
    return normalize(y, pick).astype(np.float32)


# --------------------------------------------------------------------------
# Audio engine (all DSP state persists between blocks)
# --------------------------------------------------------------------------
class Voice:
    __slots__ = ("buf", "pos", "delay", "fade", "main", "done")

    def __init__(self, buf, delay=0):
        self.buf, self.pos, self.delay = buf, 0, delay
        self.fade, self.main, self.done = None, True, False


class Engine:
    def __init__(self):
        self.p = {}
        self.voices = []
        self.pending = None      # buffer handed over by the UI thread
        self.next_buf = None     # pre-rendered next loop iteration
        self.env = 0.0
        self.phase = 0.0
        self.hold = 0            # samples left with the gate held open after a pluck
        self.onset = None        # sample offset of a pluck inside the current block
        self.last_f = 1.0
        self.cur_f = 1.0
        self.error = None
        self.b_hp, self.a_hp = butter(1, 110, "highpass", fs=SR)
        self.b_dc, self.a_dc = butter(1, 15, "highpass", fs=SR)
        self.zi_hp = np.zeros(1)
        self.zi_dc = np.zeros(1)
        self.zi_lp = np.zeros(2)
        self._tone = None
        self.scope_out = np.zeros(SCOPE, np.float32)
        self.scope_clean = np.zeros(SCOPE, np.float32)
        self.scope_gate = np.zeros(SCOPE, np.float32)
        self.hist_env = np.zeros(HIST)
        self.hist_f = np.ones(HIST)

    def trigger(self, buf):
        self.pending = buf

    def has_main(self):
        return self.pending is not None or any(v.main for v in self.voices)

    def _synth(self, n):
        out = np.zeros(n, np.float32)
        self.onset = None
        buf, self.pending = self.pending, None
        if buf is not None:
            for v in self.voices:
                if v.fade is None:
                    v.fade, v.main = 1.0, False
            self.voices.append(Voice(buf))
        i = 0
        while i < len(self.voices):
            v = self.voices[i]
            i += 1
            d, v.delay = v.delay, 0
            if d >= n:
                v.delay = d - n
                continue
            if v.main and v.pos == 0:
                self.onset = d
            m = min(n - d, len(v.buf) - v.pos)
            seg = v.buf[v.pos:v.pos + m]
            if v.fade is not None:
                ramp = np.clip(v.fade - np.arange(m) / FADE, 0, 1)
                seg = seg * ramp
                v.fade -= m / FADE
                if v.fade <= 0:
                    v.done = True
            out[d:d + m] += seg
            v.pos += m
            if v.pos >= len(v.buf):
                v.done = True
                # seamless loop: start the pre-rendered buffer on the exact sample
                # (local copy: the UI thread may clear next_buf at any moment)
                nxt = self.next_buf
                if v.main and self.p["loop"] and nxt is not None:
                    self.voices.append(Voice(nxt, delay=d + m))
                    self.next_buf = None
        self.voices = [v for v in self.voices if not v.done]
        return out

    def process(self, n):
        p = self.p
        clean = self._synth(n)

        # ---- control path: envelope follower at control rate ----
        nc = -(-n // CTRL)
        x = np.abs(clean)
        if nc * CTRL != n:
            x = np.pad(x, (0, nc * CTRL - n))
        peaks = x.reshape(nc, CTRL).max(1) * p["sens"]
        aa = math.exp(-CTRL / (p["attack"] * 1e-3 * SR))
        ar = math.exp(-CTRL / (p["release"] * 1e-3 * SR))
        env = self.env
        envs = np.empty(nc)
        for k in range(nc):
            pk = peaks[k]
            c = aa if pk > env else ar
            env = pk + c * (env - pk)
            envs[k] = env
        self.env = env
        envc = np.minimum(envs, 1.0)
        fc = map_freq(envc, p["fmin"], p["fmax"], p["blend"], p["curve"], p["inverted"])
        xs = np.concatenate(([-1.0], np.arange(nc) * CTRL + (CTRL - 1.0)))
        f = np.interp(np.arange(n), xs, np.concatenate(([self.last_f], fc)))
        self.last_f = self.cur_f = float(fc[-1])

        # ---- square oscillator, continuous phase accumulator ----
        inc = f / SR
        d = p["duty"]
        step = inc.copy()
        if self.onset is not None:
            # A pluck restarts the cycle mid-open and holds it there until the
            # envelope has risen. Without the hold, the fast cycles during the
            # rise leave the gate at a random phase that can mute the pick.
            o = self.onset
            self.hold = int(min(HOLD_MAX, HOLD_MIN + 3e-3 * p["attack"]) * SR)
            step[o] = 0.5 * d - self.phase - step[:o].sum()
            held = min(self.hold, n - o)
            step[o + 1:o + held] = 0.0
        else:
            held = min(self.hold, n)
            step[:held] = 0.0
        self.hold -= held
        ph = self.phase + np.cumsum(step)
        self.phase = float(ph[-1] % 1.0)
        ph %= 1.0
        # signed phase distance to the nearest edge -> trapezoid with edge width w.
        # w never drops below 2 samples, which keeps hard edges from aliasing badly.
        s = np.where(ph < d, np.minimum(ph, d - ph), -np.minimum(ph - d, 1.0 - ph))
        w = np.maximum(p["smooth"] * 0.5, 2.0 * inc)
        gate = np.clip(0.5 + s / w, 0.0, 1.0)
        gain = np.ones(n) if p["gate_bypass"] else 1.0 - p["depth"] * (1.0 - gate)

        # ---- audio path: distortion ----
        if p["dist_bypass"]:
            y = clean.astype(np.float64)
        else:
            if p["tone"] != self._tone:
                self._tone = p["tone"]
                fc_lp = 700.0 * (14000.0 / 700.0) ** p["tone"]
                self.b_lp, self.a_lp = butter(2, fc_lp, "lowpass", fs=SR)
            xh, self.zi_hp = lfilter(self.b_hp, self.a_hp, clean, zi=self.zi_hp)
            drive = 10 ** (p["gain"] / 20)
            y = np.tanh(drive * xh + 0.2) - math.tanh(0.2)      # slight asymmetry
            y, self.zi_dc = lfilter(self.b_dc, self.a_dc, y, zi=self.zi_dc)
            y, self.zi_lp = lfilter(self.b_lp, self.a_lp, y, zi=self.zi_lp)

        out = np.clip(y * gain * (p["volume"] * 0.6), -1.0, 1.0).astype(np.float32)

        # ---- visualisation buffers (swapped atomically, read by the UI) ----
        self.scope_out = np.concatenate((self.scope_out[n:], out))[-SCOPE:]
        self.scope_clean = np.concatenate((self.scope_clean[n:], clean))[-SCOPE:]
        self.scope_gate = np.concatenate((self.scope_gate[n:], gain))[-SCOPE:].astype(np.float32)
        self.hist_env = np.append(self.hist_env[1:], min(env, 1.0))
        self.hist_f = np.append(self.hist_f[1:], self.cur_f)
        return out


# --------------------------------------------------------------------------
# UI
# --------------------------------------------------------------------------
BG = (16, 17, 22)
PANEL = (27, 29, 37)
GRID = (44, 47, 60)
TEXT = (205, 208, 218)
DIM = (118, 123, 140)
ORANGE = (255, 150, 60)
GREEN = (90, 220, 140)
CYAN = (80, 190, 255)
RED = (240, 90, 90)
W, H = 1180, 720


class Slider:
    def __init__(self, key, label, lo, hi, val, log=False, fmt="{:.2f}"):
        self.key, self.label, self.lo, self.hi = key, label, lo, hi
        self.val = self.default = val
        self.log, self.fmt = log, fmt
        self.rect = pygame.Rect(0, 0, 0, 0)

    def norm(self):
        if self.log:
            return math.log(self.val / self.lo) / math.log(self.hi / self.lo)
        return (self.val - self.lo) / (self.hi - self.lo)

    def set_norm(self, t):
        t = min(max(t, 0.0), 1.0)
        self.val = self.lo * (self.hi / self.lo) ** t if self.log else self.lo + t * (self.hi - self.lo)

    def track(self):
        return pygame.Rect(self.rect.x, self.rect.y + 18, self.rect.w, 6)

    def hit(self, pos):
        return pygame.Rect(self.rect.x - 4, self.rect.y + 10, self.rect.w + 8, 22).collidepoint(pos)

    def drag_to(self, x):
        self.set_norm((x - self.rect.x) / self.rect.w)

    def draw(self, surf, font):
        surf.blit(font.render(self.label, True, DIM), (self.rect.x, self.rect.y))
        v = font.render(self.fmt.format(self.val), True, TEXT)
        surf.blit(v, (self.rect.right - v.get_width(), self.rect.y))
        tr = self.track()
        pygame.draw.rect(surf, GRID, tr, border_radius=3)
        fill = tr.copy()
        fill.w = int(tr.w * self.norm())
        pygame.draw.rect(surf, ORANGE, fill, border_radius=3)
        pygame.draw.circle(surf, TEXT, (tr.x + fill.w, tr.centery), 6)


class Button:
    def __init__(self, rect, label, active, action):
        self.rect, self.label, self.active, self.action = pygame.Rect(rect), label, active, action

    def draw(self, surf, font):
        on = self.active()
        pygame.draw.rect(surf, (70, 48, 26) if on else PANEL, self.rect, border_radius=4)
        pygame.draw.rect(surf, ORANGE if on else GRID, self.rect, 1, border_radius=4)
        lab = self.label() if callable(self.label) else self.label
        t = font.render(lab, True, TEXT if on else DIM)
        surf.blit(t, t.get_rect(center=self.rect.center))


def panel(surf, rect, title, font):
    pygame.draw.rect(surf, PANEL, rect, border_radius=5)
    surf.blit(font.render(title, True, DIM), (rect.x + 8, rect.y + 4))


def plot_area(rect):
    return pygame.Rect(rect.x + 6, rect.y + 22, rect.w - 12, rect.h - 28)


def minmax_trace(surf, area, data, lo, hi, color):
    """Draw a long signal as a per-pixel min/max zigzag in a single call."""
    w = area.w
    k = max(1, len(data) // w)
    d = np.asarray(data[-w * k:]).reshape(-1, k)
    w = len(d)
    ymap = lambda v: area.bottom - (np.clip(v, lo, hi) - lo) / (hi - lo) * area.h
    pts = np.empty((2 * w, 2))
    pts[0::2, 0] = pts[1::2, 0] = area.x + np.arange(w) * area.w / w
    pts[0::2, 1] = ymap(d.max(1))
    pts[1::2, 1] = ymap(d.min(1))
    pygame.draw.lines(surf, color, False, pts.tolist())


def fy(f, area):
    t = (math.log10(max(f, F_AX_LO)) - math.log10(F_AX_LO)) / (math.log10(F_AX_HI) - math.log10(F_AX_LO))
    return area.bottom - min(max(t, 0.0), 1.0) * area.h


class App:
    def __init__(self):
        pygame.display.init()   # not pygame.init(): its mixer would grab the audio device
        pygame.font.init()
        pygame.display.set_caption("Envelope Gate")
        self.screen = pygame.display.set_mode((W, H))
        self.font = pygame.font.SysFont("dejavusansmono,consolas,menlo,monospace", 13)
        self.mid = pygame.font.SysFont("dejavusansmono,consolas,menlo,monospace", 17, bold=True)
        self.big = pygame.font.SysFont("dejavusansmono,consolas,menlo,monospace", 30, bold=True)
        self.rng = np.random.default_rng()
        self.eng = Engine()
        self.sliders = [
            Slider("fmin", "Min gate freq", 0.1, 1000, 1.5, True, "{:.2f} Hz"),
            Slider("fmax", "Max gate freq", 0.1, 1000, 450, True, "{:.1f} Hz"),
            Slider("sens", "Env sensitivity", 0.1, 10, 2.2, True, "x{:.2f}"),
            Slider("attack", "Env attack", 0.1, 200, 4, True, "{:.1f} ms"),
            Slider("release", "Env release", 5, 3000, 350, True, "{:.0f} ms"),
            Slider("blend", "Lin <-> Exp blend", 0, 1, 1.0, False, "{:.2f}"),
            Slider("curve", "Mapping curvature", 0.1, 5, 1.0, True, "{:.2f}"),
            Slider("duty", "Duty cycle", 0.05, 0.95, 0.5, False, "{:.0%}"),
            Slider("depth", "Gate depth", 0, 1, 1.0, False, "{:.0%}"),
            Slider("smooth", "Edge smoothing", 0, 1, 0.12, False, "{:.2f}"),
            Slider("gain", "Distortion gain", 0, 50, 36, False, "{:.0f} dB"),
            Slider("tone", "Tone", 0, 1, 0.55, False, "{:.2f}"),
            Slider("sustain", "Sustain (T60)", 0.3, 10, 4.5, True, "{:.1f} s"),
            Slider("pick", "Picking strength", 0.05, 1, 0.85, False, "{:.2f}"),
            Slider("volume", "Volume", 0, 1, 0.5, False, "{:.0%}"),
        ]
        for i, s in enumerate(self.sliders):
            s.rect = pygame.Rect(18, 62 + i * 42, 296, 30)
            self.eng.p[s.key] = s.val
        self.eng.p.update(inverted=True, dist_bypass=False, gate_bypass=False, loop=True)
        self.mode, self.root = 1, 0
        self.drag = None            # Slider being dragged, or "map"
        self.drag_y = 0

        self.r_env = pygame.Rect(338, 62, 524, 160)
        self.r_osc = pygame.Rect(338, 230, 524, 140)
        self.r_out = pygame.Rect(338, 378, 524, 190)
        self.r_map = pygame.Rect(872, 62, 296, 290)
        self.r_info = pygame.Rect(338, 576, 830, 110)

        bx, by = 872, 362
        p = self.eng.p
        tog = lambda k: (lambda: p.__setitem__(k, not p[k]))
        self.buttons = [Button((bx + i * 100, by, 96, 28), m, (lambda i=i: self.mode == i),
                               (lambda i=i: self.set_mode(i))) for i, m in enumerate(MODES)]
        self.buttons += [
            Button((bx, by + 36, 40, 28), "<", lambda: False, lambda: self.set_root(self.root - 1)),
            Button((bx + 44, by + 36, 70, 28), lambda: root_name(self.root), lambda: True, lambda: None),
            Button((bx + 118, by + 36, 40, 28), ">", lambda: False, lambda: self.set_root(self.root + 1)),
            Button((bx + 166, by + 36, 130, 28), "Pluck [SPACE]", lambda: False, self.pluck),
            Button((bx, by + 72, 146, 28), lambda: "Inverted [I]" if p["inverted"] else "Normal [I]",
                   lambda: p["inverted"], tog("inverted")),
            Button((bx + 150, by + 72, 146, 28), "Loop [L]", lambda: p["loop"], tog("loop")),
            Button((bx, by + 108, 146, 28), "Dist bypass [D]", lambda: p["dist_bypass"], tog("dist_bypass")),
            Button((bx + 150, by + 108, 146, 28), "Gate bypass [G]", lambda: p["gate_bypass"], tog("gate_bypass")),
        ]
        self.buttons += [Button((bx + i * 150, by + 144, 146, 28), name,
                                (lambda n=name: self.preset_active(n)),
                                (lambda n=name: self.load_preset(n))) for i, name in enumerate(PRESETS)]

        self.stream = None
        self.audio_msg = "audio: sounddevice " + ("missing" if sd is None else "ok")
        if sd is not None:
            try:
                self.stream = sd.OutputStream(samplerate=SR, blocksize=BLOCK, channels=1,
                                              dtype="float32", latency=LATENCY, callback=self.callback)
                self.stream.start()
                self.audio_msg = f"audio: {SR} Hz, block {BLOCK}, latency {self.stream.latency * 1000:.0f} ms"
            except Exception as exc:
                self.stream, self.audio_msg = None, f"NO AUDIO ({exc}) - visuals only"
        elif SD_ERR:
            self.audio_msg = f"NO AUDIO ({SD_ERR}) - visuals only"
        self.sim_t = time.perf_counter()
        self.pluck()

    # ---- audio callback ----
    def callback(self, outdata, frames, time_info, status):
        try:
            outdata[:, 0] = self.eng.process(frames)
        except Exception as exc:  # never let the stream die
            outdata.fill(0)
            self.eng.error = repr(exc)

    # ---- actions ----
    def render(self):
        p = self.eng.p
        return render(self.mode, self.root, p["sustain"], p["pick"], self.rng)

    def pluck(self):
        self.eng.next_buf = None
        self.eng.trigger(self.render())

    def set_mode(self, i):
        self.mode = i
        self.pluck()

    def set_root(self, r):
        self.root = r % 25
        self.pluck()

    def preset_active(self, name):
        vals = PRESETS[name]
        return all(math.isclose(s.val, vals.get(s.key, s.default)) for s in self.sliders)

    def load_preset(self, name):
        for s in self.sliders:
            s.val = PRESETS[name].get(s.key, s.default)
            self.slider_changed(s)
        self.pluck()

    def next_preset(self):
        names = list(PRESETS)
        cur = next((i for i, n in enumerate(names) if self.preset_active(n)), -1)
        self.load_preset(names[(cur + 1) % len(names)])

    def slider_changed(self, s):
        self.eng.p[s.key] = s.val
        if s.key in ("sustain", "pick"):
            self.eng.next_buf = None   # re-render the next loop with new settings

    # ---- events ----
    def handle(self, ev):
        if ev.type == pygame.QUIT:
            return False
        if ev.type == pygame.KEYDOWN:
            p = self.eng.p
            k = ev.key
            if k == pygame.K_ESCAPE:
                return False
            if k == pygame.K_SPACE:
                self.pluck()
            elif k in (pygame.K_1, pygame.K_2, pygame.K_3):
                self.set_mode(k - pygame.K_1)
            elif k == pygame.K_LEFT:
                self.set_root(self.root - 1)
            elif k == pygame.K_RIGHT:
                self.set_root(self.root + 1)
            elif k == pygame.K_i:
                p["inverted"] = not p["inverted"]
            elif k == pygame.K_d:
                p["dist_bypass"] = not p["dist_bypass"]
            elif k == pygame.K_g:
                p["gate_bypass"] = not p["gate_bypass"]
            elif k == pygame.K_l:
                p["loop"] = not p["loop"]
            elif k == pygame.K_p:
                self.next_preset()
        elif ev.type == pygame.MOUSEBUTTONDOWN and ev.button in (1, 3):
            for s in self.sliders:
                if s.hit(ev.pos):
                    if ev.button == 3:
                        s.val = s.default
                    else:
                        self.drag = s
                        s.drag_to(ev.pos[0])
                    self.slider_changed(s)
                    return True
            if ev.button == 1:
                for b in self.buttons:
                    if b.rect.collidepoint(ev.pos):
                        b.action()
                        return True
                if self.r_map.collidepoint(ev.pos):
                    self.drag, self.drag_y = "map", ev.pos[1]
        elif ev.type == pygame.MOUSEBUTTONUP and ev.button == 1:
            self.drag = None
        elif ev.type == pygame.MOUSEMOTION and self.drag is not None:
            if self.drag == "map":
                c = self.slider("curve")
                c.val = min(max(c.val * math.exp((ev.pos[1] - self.drag_y) * 0.01), c.lo), c.hi)
                self.drag_y = ev.pos[1]
                self.slider_changed(c)
            else:
                self.drag.drag_to(ev.pos[0])
                self.slider_changed(self.drag)
        elif ev.type == pygame.MOUSEWHEEL:
            pos = pygame.mouse.get_pos()
            if self.r_map.collidepoint(pos):
                b = self.slider("blend")
                b.set_norm(b.norm() + 0.05 * ev.y)
                self.slider_changed(b)
            for s in self.sliders:
                if s.rect.collidepoint(pos):
                    s.set_norm(s.norm() + 0.01 * ev.y)
                    self.slider_changed(s)
        return True

    def slider(self, key):
        return next(s for s in self.sliders if s.key == key)

    # ---- drawing ----
    def draw(self):
        scr, font, e, p = self.screen, self.font, self.eng, self.eng.p
        scr.fill(BG)
        scr.blit(self.mid.render("ENVELOPE GATE", True, ORANGE), (18, 16))
        scr.blit(font.render("inverted envelope-controlled gate", True, DIM), (18, 38))

        f, env = e.cur_f, min(e.env, 1.0)
        col = CYAN if f >= 20 else ORANGE
        scr.blit(self.big.render(f"{f:8.2f} Hz", True, col), (338, 14))
        tag = "audio-rate" if f >= 20 else "rhythmic chop"
        scr.blit(font.render(tag, True, col), (560, 18))
        scr.blit(font.render(f"period {1000 / f:.1f} ms", True, DIM), (560, 36))
        bar = pygame.Rect(700, 24, 230, 14)
        pygame.draw.rect(scr, GRID, bar, border_radius=3)
        pygame.draw.rect(scr, GREEN, (bar.x, bar.y, int(bar.w * env), bar.h), border_radius=3)
        scr.blit(font.render(f"env {env:.2f}", True, TEXT), (bar.right + 8, 22))

        for s in self.sliders:
            s.draw(scr, font)
        for b in self.buttons:
            b.draw(scr, font)

        # envelope + frequency history
        panel(scr, self.r_env, "envelope (green)  /  gate freq, log 0.1-1000 Hz (orange)  ~4 s", font)
        a = plot_area(self.r_env)
        xs = a.x + np.arange(HIST) * a.w / (HIST - 1)
        pts = np.column_stack((xs, a.bottom - e.hist_env * a.h))
        pygame.draw.lines(scr, GREEN, False, pts.tolist(), 2)
        fys = [fy(v, a) for v in e.hist_f]
        pygame.draw.lines(scr, ORANGE, False, np.column_stack((xs, fys)).tolist(), 1)

        # oscillator / gate gain
        panel(scr, self.r_osc, f"gate gain (square osc)   last {SCOPE / SR * 1000:.0f} ms", font)
        a = plot_area(self.r_osc)
        minmax_trace(scr, a, e.scope_gate, -0.05, 1.05, CYAN)

        # output
        panel(scr, self.r_out, "output (orange)   clean guitar (grey)", font)
        a = plot_area(self.r_out)
        pygame.draw.line(scr, GRID, (a.x, a.centery), (a.right, a.centery))
        minmax_trace(scr, a, e.scope_clean, -1, 1, (85, 88, 100))
        minmax_trace(scr, a, e.scope_out, -1, 1, ORANGE)

        self.draw_map()

        # info / signal chain
        panel(scr, self.r_info, "signal chain", font)
        x0, y0 = self.r_info.x + 10, self.r_info.y + 26
        resp = "1-env" if p["inverted"] else "env"
        lines = [
            (f"Control: clean -> env [{p['attack']:.1f}/{p['release']:.0f} ms] -> "
             f"f = map({resp}) = {f:.1f} Hz -> square osc, duty {p['duty']:.0%}", TEXT),
            (f"Audio:   clean -> {'(bypassed)' if p['dist_bypass'] else 'distortion %.0f dB' % p['gain']} -> "
             f"{'(gate bypassed)' if p['gate_bypass'] else 'x gate depth %.0f%%' % (p['depth'] * 100)} -> out", TEXT),
            (f"{MODES[self.mode]} on {root_name(self.root)}   loop {'on' if p['loop'] else 'off'}   "
             f"{self.audio_msg}" + (f"   ERR {e.error}" if e.error else ""), DIM),
            ("SPACE pluck  1/2/3 mode  </> root  I inv  D dist  G gate  L loop  P preset  "
             "r-click reset  wheel fine", DIM),
        ]
        for i, (t, c) in enumerate(lines):
            scr.blit(font.render(t, True, c), (x0, y0 + i * 19))
        pygame.display.flip()

    def draw_map(self):
        scr, font, p, e = self.screen, self.font, self.eng.p, self.eng
        panel(scr, self.r_map, "mapping  drag: curve  wheel: blend", font)
        a = plot_area(self.r_map).inflate(-30, -44)
        a.x += 12
        a.y += 2
        for dec in (0.1, 1, 10, 100, 1000):
            y = fy(dec, a)
            pygame.draw.line(scr, GRID, (a.x, y), (a.right, y))
            scr.blit(font.render(f"{dec:g}", True, DIM), (a.x - 30, y - 7))
        envs = np.linspace(0, 1, 120)
        xs = a.x + envs * a.w
        args = (p["fmin"], p["fmax"])
        for b, c, wdt in ((0.0, (70, 74, 90), 1), (1.0, (70, 74, 90), 1),
                          (p["blend"], ORANGE, 2)):
            fs = map_freq(envs, *args, b, p["curve"], p["inverted"])
            pygame.draw.lines(scr, c, False, [(x, fy(v, a)) for x, v in zip(xs, fs)], wdt)
        env = min(e.env, 1.0)
        pygame.draw.circle(scr, GREEN, (int(a.x + env * a.w), int(fy(e.cur_f, a))), 6)
        scr.blit(font.render("env 0", True, DIM), (a.x, a.bottom + 4))
        t = font.render("env 1", True, DIM)
        scr.blit(t, (a.right - t.get_width(), a.bottom + 4))
        t = font.render(f"curve {p['curve']:.2f}  blend {p['blend']:.2f}", True, TEXT)
        scr.blit(t, (self.r_map.right - t.get_width() - 8, self.r_map.y + 4 + 16))

    # ---- main loop ----
    def tick_loop(self):
        e = self.eng
        if e.p["loop"]:
            if e.next_buf is None:
                e.next_buf = self.render()
            if not e.has_main():
                buf, e.next_buf = e.next_buf, None
                e.trigger(buf)

    def run(self):
        clock = pygame.time.Clock()
        running = True
        while running:
            for ev in pygame.event.get():
                if not self.handle(ev):
                    running = False
            self.tick_loop()
            if self.stream is None:  # no audio device: run the DSP in real time anyway
                now = time.perf_counter()
                while now - self.sim_t >= BLOCK / SR:
                    self.eng.process(BLOCK)
                    self.sim_t += BLOCK / SR
            self.draw()
            clock.tick(60)
        if self.stream is not None:
            self.stream.stop()
            self.stream.close()
        pygame.quit()


if __name__ == "__main__":
    App().run()
    sys.exit(0)
