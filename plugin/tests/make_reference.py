#!/usr/bin/env python3
"""Writes ref_input.wav and the gate gain the Python prototype computes for it.

    python plugin/tests/make_reference.py

The plugin's control path runs one 16-sample step behind the prototype, so the
prototype starts with the phase the plugin has reached after that first step.
"""
import os
import sys

import numpy as np
from scipy.io import wavfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", ".."))
import envelope_gate as g  # noqa: E402

BASE = dict(fmin=1.5, fmax=450.0, sens=2.2, attack=4.0, release=350.0, blend=1.0, curve=1.0,
            duty=0.5, depth=1.0, smooth=0.12, volume=1.0, gain=0.0, tone=0.5, inverted=True,
            loop=False, dist_bypass=True, gate_bypass=False)
GROWL = {k: v for k, v in g.PRESETS["Growl"].items() if k in BASE}
CASES = {   # name: (parameters, sample offset of a retrigger or None)
    "default": ({}, None),
    "growl": (GROWL, None),
    "normal": (dict(inverted=False, blend=0.3, curve=2.0, duty=0.3, depth=0.7, smooth=0.5), None),
    "retrigger": ({}, 3001),
}


class DoubleEngine(g.Engine):
    """The prototype's envelope runs in float32, whose rounding adds up to about
    0.2 % of a gate cycle over a second. The plugin uses double, so compare there."""

    def _synth(self, n):
        return super()._synth(n).astype(np.float64)


def gate_gain(x, params, onset):
    e = DoubleEngine()
    e.p = {**BASE, **params}
    p = e.p
    f0 = float(g.map_freq(0.0, p["fmin"], p["fmax"], p["blend"], p["curve"], p["inverted"]))
    e.last_f = f0
    e.phase = (g.CTRL * f0 / g.SR) % 1.0
    v = g.Voice(x)
    v.main = False      # not a pluck: no retrigger
    e.voices.append(v)
    if onset is not None:
        e.voices.append(g.Voice(np.zeros(len(x), np.float32), delay=onset))
    out = []
    for _ in range(len(x) // g.BLOCK):
        e.process(g.BLOCK)
        out.append(e.scope_gate[-g.BLOCK:].copy())
    return np.concatenate(out)


if __name__ == "__main__":
    n = 86 * g.BLOCK    # ~1 s
    x = np.zeros(n, np.float32)
    pluck = g.render(1, 0, 1.0, 0.85, np.random.default_rng(1))[:n - 3001]
    x[3001:3001 + len(pluck)] = pluck
    wavfile.write(os.path.join(HERE, "ref_input.wav"), g.SR, x)
    for name, (params, onset) in CASES.items():
        wavfile.write(os.path.join(HERE, f"ref_gate_{name}.wav"), g.SR, gate_gain(x, params, onset))
