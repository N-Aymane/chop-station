# Chop Station

<img src="assets/chop-station-icon.png" width="112" alt="Chop Station application icon">

Chop Station is a native JUCE sampler instrument that turns imported audio into playable slices, with optional offline AI separation into drums, bass, vocals and other instruments. Windows x64 VST3 and standalone are the tested build targets. macOS VST3 and AU are configured for later platform builds.

![Chop Station Windows editor with full-audio transport, waveform and stem mixer](reports/testing/full-audio-transport/editor-preview-final.png)

**[Download the Windows installer (.exe)](https://github.com/N-Aymane/chop-station/releases/latest/download/ChopStation-Windows-x64-Setup.exe)** · [Watch the real-music AI demonstration](https://github.com/N-Aymane/chop-station/releases/download/v0.1.0/Chop-Station-AI-Test-1921.mp4)

## Install on Windows

1. Download and run **ChopStation-Windows-x64-Setup.exe** from the [latest release](https://github.com/N-Aymane/chop-station/releases/latest).
2. Complete the installation. It installs the standalone app, offline AI model and runtime, and the VST3 into `C:\Program Files\Common Files\VST3`.
3. Open **Chop Station** from the Windows Start menu, or load the instrument in your DAW.

The installer includes the Visual C++ runtime prerequisite and installs it automatically if required. End users do not need Visual Studio, CMake, Python, Git or an internet connection to run the installed sampler and stem engine.

- **FL Studio:** open **Options > Manage Plugins**, then **Find installed plugins**. Search for Chop Station in the instrument list. [FL Studio plugin installation guide](https://www.image-line.com/fl-studio-learning-content/fl-studio-online-manual/html/basics_externalplugins.htm)
- **Ableton Live:** enable the **VST3 Plug-In System Folders** option in Settings/Preferences > Plug-Ins, rescan if needed, then find Chop Station in the Plug-Ins browser. [Ableton Windows VST guide](https://help.ableton.com/hc/en-us/articles/209071729-Using-VST-plug-ins-on-Windows)

The [v0.1.0 VST3 ZIP](https://github.com/N-Aymane/chop-station/releases/download/v0.1.0/ChopStation-Windows-x64.zip) remains available for manual VST3 installation.

## Features

- Graphite studio interface with tactile pads, precision rotary controls, a dedicated waveform toolbar, colored stem meters and responsive layouts.
- WAV and MP3 import, waveform zoom, tempo/key estimates, and smart, equal-grid or manual slicing.
- Full-audio audition in the editor, with play/pause, stop, position seeking and elapsed/total time. Listen to the original mix or focused stem continuously at its original speed, independently of the pads.
- Four banks of 16 pads, MIDI Learn, velocity and full-level modes, and 32 preallocated stereo voices.
- Mono pads toggle for sample-chopping performances where a new pad cuts off previous pads with a short click-prevention fade.
- Per-pad playback mode, choke group, pitch, granular stretch, filter, drive, envelope, volume, pan and output routing.
- Offline four-stem separation with a locally packaged full-precision HTDemucs model.
- Beat kit mode selects a rhythmically active passage and proposes up to 64 usable one-shots and phrases across dedicated drum, bass, vocal and instrumental banks.
- Embedded audio, separated stems and pad settings in DAW state and portable `.chop` presets.
- Raw WAV slice export and recorded MIDI performance export.

## Build on Windows

Use Visual Studio 2022 with the Desktop development with C++ workload and Windows SDK, CMake 3.22 or newer, and Git. The CMake project uses JUCE 8.0.12 from `dependencies/JUCE` when present, otherwise it fetches that version.

For a build with offline AI stems, run the optional dependency setup first. The script downloads the pinned model and runtime and verifies the published SHA-256 checksums.

```powershell
pwsh -File scripts/fetch-ai-dependencies.ps1
```

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target ChopStation_VST3 ChopStation_Standalone ChopStationSmoke --parallel 1 -- /nr:false /p:MultiProcessorCompilation=true /p:CL_MPCount=6
ctest --test-dir build -C Release --output-on-failure
```

The VST3 is generated under `build/ChopStation_artefacts/Release/VST3/Chop Station.vst3`. Copy the entire bundle to a VST3 directory scanned by FL Studio and rescan plugins. The standalone executable is under `build/ChopStation_artefacts/Release/Standalone`.

### Build the Windows installer

Developers can reproduce the installer after building both Release targets with the AI dependencies installed. Install [Inno Setup 6](https://jrsoftware.org/isinfo.php), download the signed [Microsoft x64 redistributable](https://aka.ms/vc14/vc_redist.x64.exe) to `dependencies/vc_redist.x64.exe`, and run:

```powershell
pwsh -File scripts/build-windows-installer.ps1
```

The build outputs `build/installer/ChopStation-Windows-x64-Setup.exe`. This installer packages both Release targets, their model and runtime files, a Start menu shortcut, an optional desktop shortcut, and an uninstaller.

### Offline stems

The optional local AI build uses the ONNX Runtime 1.23.2 x64 distribution at `dependencies/onnxruntime-win-x64-1.23.2` and the verified HTDemucs model at `dependencies/models/htdemucs.onnx`. CMake packages the native runtime and full-precision model beside each plugin binary. Override `CHOP_ONNX_ROOT` and `CHOP_STEM_MODEL` for other installations. A sampler-only build is also supported when the runtime headers are absent. See [model attribution](MODEL-NOTICE.md).

## Workflow

1. Drop a WAV or MP3 onto the editor or select **Import audio**. Import and analysis run in the background.

   To hear the entire file before chopping, select **Play full** in the waveform transport. Pause or stop at any time, and use the position slider to choose a different start point. The transport follows the focused original mix or separated stem and uses the master stereo output. Trigger a pad to return to chopped playback.
2. Choose Smart or Grid chop, change the grid count or sensitivity, or use Manual. Drag an interior marker to move it. Right-click the waveform to add or delete a marker. Zero-crossing snap defaults to on.
3. Play the active bank of pads with the mouse or MIDI notes 36–51. Use **MIDI learn** for custom controller notes, or select a controller template. Shift-drag a pad to export its raw WAV slice.
4. Set the selected pad's playback mode, reverse, pitch, stretch, filter, choke group, envelope, level, pan or stereo output.
5. Record MIDI performance, stop recording and drag the MIDI handle into a compatible host.
6. Save the FL Studio project. The instrument embeds the source audio and pad state in its plugin state so subsequent loads can restore the sample without its original path.
7. Use **Preset** to save or load a self-contained `.chop` instrument preset.
8. Select **Split stems** or click a stem button to start offline AI separation. After the background job, click Drums, Bass, Vocals or Other to focus that isolated audio and make its chops playable. Select **Original mix** to return to the original waveform. Stem solo, mute and level controls also affect original-mix pad playback when the full stems are available.
9. Select **Beat kit** to find a rhythmically active passage and automatically populate Bank A with drum hits, B with bass phrases, C with vocal snippets and D with instrumental phrases. The kit favors active sections, clear attacks, short musical lengths, and avoids overlapping or silent candidates. You can audition each pad, adjust the start marker, edit its parameters or export it. Clicking Beat kit replaces existing pad assignments, but the original source audio stays embedded. All four separated stems cover the full original timeline, including when the kit uses a selected passage.

## Verification checklist

- Scan the VST3 in FL Studio and verify audio from the piano roll and mouse pads.
- Import WAV and MP3 fixtures, compare chop timing, adjust markers, and listen for boundary clicks.
- Verify gate, one-shot, choke groups, MIDI learn, all four banks and enabled stereo outputs.
- Save and reopen a project after moving the original file.
- Measure audio callback performance and slicing speed with a representative sample on the target hardware.
- Test WAV and MIDI drag-out in FL Studio. MIDI export depends on host support for external file dragging.

## Scope and limitations

The implementation provides the core sampler, slice analysis, editor and local four-stem engine when the model is packaged. Automatic tempo/key estimation, sample curation and granular stretch require listening and accuracy validation. The current importer rejects audio over 48 million samples per channel to bound embedded state size. Stem separation uses the same source-length limit and processes the entire recording in overlapping chunks. Long recordings may require substantial processing time, RAM and project storage. Controller mappings are templates and can be adjusted using MIDI Learn.

The full-precision HTDemucs model runs on CPU. Processing time depends on hardware and clip length. Musical stem quality and FL Studio behavior require listening and DAW testing with representative user samples. macOS installation packages require a separate Apple build environment.

## Local validation

Version 0.2.0 passed automated editor layout checks at 1000 × 700, 1200 × 760 and 1800 × 1100, including parameter readout conversion. Native editor captures were also checked with the original mix and separated vocal audio. The redesigned VST3 passed pluginval strictness level 5.

The Windows x64 release was built with MSVC 2022 and passed pluginval strictness level 5. The core smoke test checks WAV import, MIDI playback, 16/32-pad slicing, marker edits and embedded state. An additional MP3 test verified decoded audio. Two 30-second synthetic impulse-fixture runs completed offline with four aligned stems in 47.1–50.3 seconds on an Intel Core i5-11400H. The result was finite, played through MIDI, and restored from embedded project state. The normalized stem-sum RMS error against the synthetic fixture was 0.668; this nonmusical signal is outside the model's intended music domain, so it is not an evaluation of musical isolation quality.

### Real-music AI test

The released processor and editor were tested with a 30-second MP3 excerpt of Daisy Martin and the Tampa Blue Jazz Band's 1921 recording of [Keep On Going](https://commons.wikimedia.org/wiki/File:Keep_on_Going_-_Daisy_Martin_(1921).mp3), identified by Wikimedia Commons as a public-domain sound recording in the United States.

| Measurement | Result |
| --- | --- |
| Input | 30.04 seconds, 44.1 kHz stereo MP3 excerpt |
| Offline CPU separation | 44.25 seconds on Intel Core i5-11400H |
| Output | Four aligned stereo stems with finite samples |
| Relative stem-sum RMS error | 1.32% |
| Isolated-stem MIDI playback | Passed |
| Embedded audio and stem state restore | Passed |

The model output contained much stronger vocals and accompaniment than drums or bass, which were very faint in this historical recording. The stem-sum error measures consistency of the combined output with the input. Separation accuracy across different music styles still requires a larger listening evaluation.

The [52-second demonstration video](https://github.com/N-Aymane/chop-station/releases/download/v0.1.0/Chop-Station-AI-Test-1921.mp4) includes actual JUCE editor captures, the original mix, individual model outputs and a MIDI-triggered chop performance.

## Documentation

- [Technical architecture](docs/architecture.md)
- [Validation results and reproducible tests](docs/validation.md)
- [Model attribution](MODEL-NOTICE.md)

## Licensing and dependencies

The Chop Station source is publicly available for inspection. A project-level license has not been selected. JUCE is available under its [AGPLv3 and commercial licensing options](https://juce.com/get-juce/). ONNX Runtime and HTDemucs retain their respective upstream licenses; the model attribution and Demucs license are included in this repository.

The editor embeds Inter and JetBrains Mono under the SIL Open Font License. Their notices are included in [assets/fonts](assets/fonts) and the Windows installation.

MP3 import uses the embedded [minimp3 decoder](third_party/minimp3), licensed under CC0 1.0 Universal.
