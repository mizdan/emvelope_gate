# Envelope Gate

Inverted envelope-controlled gating effect on a Karplus–Strong guitar, in a single Python file.
Each pluck starts with the gate open, so the pick attack is always heard.
Harder picking gives slow chopping; as the note decays the gate speeds up into audio-rate, metallic modulation.

```
Control: clean guitar -> envelope follower -> f = map(env) -> square oscillator
Audio:   clean guitar -> distortion -> x gate -> output
```

## Run

```bash
python3 -m venv .venv
source .venv/bin/activate
pip install -r requirements.txt
python envelope_gate.py
```

The virtual environment keeps these packages apart from system-wide ones; an older SciPy next to NumPy 2 crashes on import.
On Debian/Ubuntu, `venv` may need `sudo apt install python3-venv`.

On Linux, sounddevice needs PortAudio (`sudo apt install libportaudio2`).

## Controls

- **Keys:** SPACE pluck, 1/2/3 note / power chord / chug, LEFT/RIGHT root note, I invert, D distortion bypass, G gate bypass, L loop, P next preset, ESC quit.
- **Sliders:** drag, right-click to reset, mouse wheel for fine steps.
- **Presets:** Default and Growl buttons; add your own in `PRESETS` at the top of the file.
- **Mapping plot:** drag up/down for curvature, mouse wheel for linear/exponential blend.

If you hear dropouts, set `LATENCY = "high"` at the top of the file.

## Plugin

[`plugin/`](plugin/) holds a VST3 version of the gate for live guitar, built with JUCE.
