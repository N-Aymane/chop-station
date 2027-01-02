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
| Windows installer | Installed successfully into Program Files and the standard VST3 directory, without a restart |
| Installed standalone | Launched successfully with a responsive main window |
| Installed VST3 | Pluginval strictness level 5 passed from the system VST3 directory |
| v0.2.0 editor layout | Passed bounds and overlap checks at 1000 × 700, 1200 × 760 and 1800 × 1100 |
| v0.2.0 native UI | Original mix and vocal stem captures inspected; parameter unit conversion and empty-pad display checked |
| v0.2.1 MP3 decoder | Passed stereo 192 kbps CBR without Xing header, mono 22.05 kHz VBR, and a 14m 41s stereo recording (38,867,328 frames at 44.1 kHz); all imported with assigned slices |
| v0.2.1 VST3 | Pluginval strictness level 5 passed |
| v0.3.0 Beat kit | A local 14m 41s stereo recording yielded a 41.5s automatically selected excerpt and 57 non-overlapping candidates across four stem banks (16 drums, 16 bass, 12 vocals, 13 other) |
| v0.3.0 stem controls | Direct Drums click starts separation on long audio; all four stem buttons switch the waveform and pad source; kit mode switches to the associated bank |
| v0.3.0 playback and state | MIDI audio rendering passed for each curated stem bank; original audio, embedded excerpt, excerpt offset and kit mode restored successfully |
| v0.3.0 VST3 | Pluginval strictness level 5 passed |
| v0.3.1 Mono pads | Mouse and MIDI triggers cut the previous pad with a 2 ms fade; polyphonic mode allows overlap; enabling mono retains the most recent pad; project state restores the setting |
| v0.3.1 UI and VST3 | Controls fit at minimum, default and maximum sizes; the native Mono pads toggle was verified with loaded audio; pluginval strictness level 5 passed |
| v0.3.2 full-length stems | A 310-second, 22.05 kHz synthetic test with audio at the beginning and end produced four full-length aligned stereo stems. All four stem buttons covered the original timeline and Beat kit kept those full-length stems. |
| v0.3.2 audio and mixer | The standard 30-second, 44.1 kHz AI test passed in 41.2 seconds with finite aligned outputs and embedded state restore. Muting all stems silenced original-mix pads, and soloing a full-length stem produced isolated audio through those pads. Core tests and pluginval strictness level 5 passed. |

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

## Real-music AI benchmark

The second test used the actual released processor and editor with a public-domain 1921 recording of [Keep On Going by Daisy Martin with Tampa Blue Jazz Band](https://commons.wikimedia.org/wiki/File:Keep_on_Going_-_Daisy_Martin_(1921).mp3). A 30-second excerpt starting 25 seconds into the recording was converted to a 44.1 kHz stereo MP3 before import. The decoded duration was 30.04 seconds.

| Measurement | Result |
| --- | --- |
| CPU inference and stem analysis | 44.25 seconds |
| Detected tempo | 117 BPM (estimate) |
| Detected key | D# minor (estimate) |
| Stem count and alignment | 4, aligned stereo buffers |
| Relative RMS stem-sum error | 0.0132 (1.32%) |
| Finite output samples | Passed |
| MIDI pad audio render | Passed |
| Embedded state restore | Passed |

The model output RMS levels were 0.02469 for vocals, 0.01496 for other, 0.000405 for drums and 0.0000357 for bass. The low drum and bass levels are specific to this vintage source and the model's assignments. The relative RMS error describes how closely the summed stems reconstruct the original signal; isolated-source quality requires listening against known references across a wider sample set.

[View the 52-second video on the v0.1.0 release](https://github.com/N-Aymane/chop-station/releases/download/v0.1.0/Chop-Station-AI-Test-1921.mp4). It presents the original recording, real separation progress, isolated audio and sampler output with actual JUCE editor captures.

## Stability and performance cycle (2027-01-01, development)

The optimized Windows Release VST3, standalone and test executable rebuilt successfully. CTest passed both suites, including 210 render cases covering five sample rates, seven block sizes, mono/stereo source material, main/auxiliary/fallback routing, MIDI timing, gate, silence and finite output. Additional checks cover v1–4 state compatibility, malformed audio/state and worker recovery, invalid stem input and queue overflow. Pluginval strictness 5 passed. The synthetic MP3 import, 30-second HTDemucs test (41.528 s) and 310-second full-stem test (76.34 s wall time) passed on the final optimized build.

The offline 36-scenario callback benchmark used an Intel Core i5-11400H with 12 logical processors. The worst measured deadline ratio (96 kHz, 512 frames, 32 voices, drive/stretch) fell from 123.8% to 90.3% and 91.4% in two optimized runs. Neither optimized run had a deadline-exceeding scenario. Timing is from an offline harness and depends on scheduling. Actual DAW scheduling, allocation instrumentation and maximum-size memory stress are still pending.

Detailed results, scope, commands, limitations, independent review and comparison are recorded in the [consolidated engineering report](../reports/audits/stability-cycle-engineering-report.md) and [machine-readable results](../reports/testing/stability-cycle/final-results.json).

## Outstanding host and quality checks

- FL Studio plugin scanning, piano-roll playback, mixer-bus routing, MIDI/WAV drag-out and FLP recall.
- Choke, gate, velocity and controller-template behavior on physical hardware.
- Musical tempo/key estimation, time-stretch and stem separation listening tests.
- Audio callback allocation and timing instrumentation under load.
- macOS Intel and Apple Silicon VST3/AU builds; Ableton Live and Logic Pro host compatibility.
