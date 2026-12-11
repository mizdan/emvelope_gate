# EnvelopeGate

VST3 gate whose speed follows your playing: a hard pick chops slowly, and as
the note decays the gate speeds up into audio-rate, metallic modulation. Zero
latency. The DSP is a port of the Python prototype in
[`../envelope_gate.py`](../envelope_gate.py), without its string synth and
distortion.

## Interface

- **Sliders:** drag, or scroll for fine steps. Right-click resets; double-click
  the value to type one.
- **Mapping plot:** drag up/down for curvature, scroll for the linear/exponential
  blend, right-click to reset both. The green dot is where you are playing now.
  With Tempo Sync on, the curve shows the divisions as steps.
- **Pick lamp:** flashes on every detected pick. Use it to set Pick Threshold.
- **Presets:** arrows step through them, the name opens the list, and a star
  marks one you have changed. They leave Envelope Source, Pick Threshold and
  Output alone, but do set Env Sensitivity. They live in `source/Presets.h`.

## Using it

- **Before a distortion:** leave Envelope Source on Input.
- **After a distortion:** distortion flattens the dynamics the gate follows.
  Set Envelope Source to Sidechain and route the clean guitar to the plugin's
  sidechain. This is the prototype's signal chain.

Set Env Sensitivity first. If the gate stays at Min Gate Freq, lower it; if it
never gets down to Min on a hard pick, raise it. With Sidechain selected and
nothing routed to it, the gate sits at Max Gate Freq.

| Control | Range | Notes |
|---|---|---|
| Min / Max Gate Freq | 0.1–1000 Hz | Gate speed at full and at zero envelope (swapped when Inverted is off). |
| Tempo Sync | on/off | Below 20 Hz the speed steps through straight divisions of the host tempo (1/4, 1/8, 1/16...); above, it glides freely. |
| Inverted | on/off | On: loud is slow. Off: loud is fast. |
| Lin/Exp Blend, Mapping Curvature | 0–1, 0.1–5 | Shape of the envelope-to-speed curve. |
| Envelope Source | Input / Sidechain | What the envelope and the pick detector listen to. |
| Env Sensitivity, Attack, Release | 0.1–10x, 0.1–200 ms, 5–3000 ms | Envelope follower. |
| Pick Retrigger | on/off | On: each pick opens the gate and restarts the cycle. Off: the gate runs freely, or on the host's beat grid with Tempo Sync. |
| Pick Threshold | 1.05–8 | Lower catches softer picks; raise it if the gate retriggers mid-note. |
| Duty Cycle, Gate Depth, Edge Smoothing | 5–95 %, 0–100 %, 0–1 | Shape of the gate. |
| Output | ±24 dB | |

## Building

JUCE 8 is required. Point at an existing checkout:

```
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DJUCE_DIR=/path/to/JUCE
cmake --build build -j
cp -r build/EnvelopeGate_artefacts/Release/VST3/EnvelopeGate.vst3 ~/.vst3/
```

### Windows

GitHub Actions builds and tests the Windows x64 plugin on every push that
touches `plugin/`. Download `EnvelopeGate-VST3-Windows` from the run's page
under Actions and follow its `INSTALL.txt`.

## Tests

```
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DJUCE_DIR=/path/to/JUCE -DGATE_BUILD_TESTS=ON
cmake --build build -j
./build/EnvelopeGateTest_artefacts/Release/EnvelopeGateTest [clean_guitar.wav]
```

`EnvelopeGateRender out.png [width] [preset=Name] [id=value ...]`, built with
the tests, draws the interface to an image without a DAW.

The tests compare the gate with the prototype's output sample by sample, and cover
sync, sidechain, bus layouts, block sizes and sample rates. Given a recording,
they also check that the gate is open on every detected pick. After changing
the prototype's DSP, rebuild the reference with `python tests/make_reference.py`.

`source/AttackDetector.h` is copied unchanged from the envelope_guitar project.
