# Envelope Gate

Inverted envelope-controlled gating effect on a Karplus–Strong guitar, in a single Python file.
Harder picking gives slow chopping; as the note decays the gate speeds up into audio-rate, metallic modulation.

```
Control: clean guitar -> envelope follower -> f = map(env) -> square oscillator
Audio:   clean guitar -> distortion -> x gate -> output
```

## Run

```bash
pip install pygame numpy scipy sounddevice
python envelope_gate.py
```

On Linux, sounddevice needs PortAudio (`sudo apt install libportaudio2`).

## Controls

- **Keys:** SPACE pluck, 1/2/3 note / power chord / chug, LEFT/RIGHT root note, I invert, D distortion bypass, G gate bypass, L loop, ESC quit.
- **Sliders:** drag, right-click to reset, mouse wheel for fine steps.
- **Mapping plot:** drag up/down for curvature, mouse wheel for linear/exponential blend.

If you hear dropouts, set `LATENCY = "high"` at the top of the file.
