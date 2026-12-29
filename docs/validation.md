# Validation and reproducibility

## Verified Windows build

| Item | Result |
| --- | --- |
| Compiler | Visual Studio 2022 MSVC 19.44 |
| JUCE | 8.0.12 |
| ONNX Runtime | 1.23.2, Windows x64 CPU |
| VST3 and standalone | Built successfully in Release |
| Tracktion pluginval | Strictness level 5, success |
| Core CTest smoke test | Passed |
| MP3 fixture | Import and non-silent decode passed |
| Four-stem inference | Four aligned finite stereo buffers, MIDI playback and embedded state restore passed |

## Run the core tests

From the build root, after completing the README's build commands:

```powershell
ctest --test-dir build -C Release --output-on-failure
```

The test writes a temporary synthetic impulse-train WAV, imports it, triggers a pad using MIDI, checks 16- and 32-slice assignment, edits a marker, saves the state, removes the original file, and verifies embedded state restoration.

To test a local MP3 of your own choosing:

```powershell
& .\build\Release\ChopStationSmoke.exe --mp3 (Resolve-Path '.\path\to\sample.mp3').Path
```

## Run the offline AI benchmark

The AI dependencies must be installed and the VST3 target must be built first.

```powershell
$model = (Resolve-Path '.\build\ChopStation_artefacts\Release\VST3\Chop Station.vst3\Contents\x86_64-win\htdemucs.onnx').Path
& .\build\Release\ChopStationSmoke.exe --ai $model
```

The benchmark runs a 30-second synthetic impulse fixture through the bundled full-precision model, checks output lengths and finite samples, plays the isolated drum stem, and verifies stem audio and mixer state restoration.

On an Intel Core i5-11400H (6 cores, 12 logical processors), two runs took 47.1–50.3 seconds. The relative RMS error against the original impulse fixture after summing the stems was 0.668. The fixture is a synthetic signal outside the model's intended musical domain. These numbers establish integration behavior and reference CPU timing; musical isolation and artifact quality still require representative listening tests.

## Outstanding host and quality checks

- FL Studio plugin scanning, piano-roll playback, mixer-bus routing, MIDI/WAV drag-out and FLP recall.
- Choke, gate, velocity and controller-template behavior on physical hardware.
- Musical tempo/key estimation, time-stretch and stem separation listening tests.
- Audio callback allocation and timing instrumentation under load.
- macOS Intel and Apple Silicon VST3/AU builds; Ableton Live and Logic Pro host compatibility.
