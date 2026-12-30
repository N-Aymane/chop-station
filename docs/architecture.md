# Architecture

Chop Station is a native C++17 JUCE instrument. CMake builds the shared instrument code, a VST3 wrapper and a standalone application. macOS builds additionally request the AU wrapper.

## Components

| File | Responsibility |
| --- | --- |
| `Source/Processor.*` | Voice allocation, MIDI routing, audio import, pad state, stem jobs, export and host state serialization |
| `Source/SliceAnalysis.*` | Waveform peaks, transient detection, estimated tempo and key, slicing and zero-crossing adjustment |
| `Source/Mp3Import.*` | Streaming native MP3 decoding with minimp3 and bounded sample storage |
| `Source/StemSeparation.*` | Local ONNX Runtime session, resampling, overlapped HTDemucs inference and the four resulting audio buffers |
| `Source/Editor.*` | File import, waveform editing, stem mixer, pad matrix, controls, preset and export interactions |
| `Source/StudioTheme.*` | Native JUCE control styling, embedded typography, hardware-inspired controls and readouts |
| `Tests/Smoke.cpp` | Core sampler tests, optional MP3 import test, offline model benchmark and editor snapshot |

## Audio and worker flow

```mermaid
flowchart TD
    I[WAV or MP3 import] --> W[Background worker]
    W --> A[Decoded audio and analysis]
    A --> S[Immutable state snapshot]
    A --> O[Optional local ONNX separation]
    O --> F[Drums / Bass / Vocals / Other]
    F --> S
    U[Waveform and pad editor] --> S
    S --> P[Preallocated 32-voice render engine]
    M[MIDI events and pad triggers] --> P
    P --> B[Master and optional stereo output buses]
    S --> H[Versioned embedded host state]
```

The processor publishes a new state snapshot when audio, slices, parameters or mixer settings change. The audio callback protects the currently read snapshot with an atomic hazard pointer. Older snapshots are reclaimed by the writer after they are no longer visible to the audio thread. Pad mouse events enter a bounded queue; note messages are parsed directly from MIDI buffer bytes. The callback renders preallocated voices and avoids explicit dynamic allocation or mutex acquisition. This design has been smoke-tested, but dedicated real-time allocation instrumentation remains pending.

The processor publishes stem and stereo peak levels and the current playback source through atomic values for the editor's meters and waveform playhead.

An import generation and separation generation prevent stale worker results from replacing the current audio. Separation uses one background worker and can be cancelled between inference chunks.

## Slicing and playback

The initial sampler assigns 16 slices across an imported source. Grid mode supports 4, 8, 16 or 32 divisions. Banks each contain 16 pads; the selected bank receives default MIDI notes 36–51. Individual notes can be learned and individual pads can be assigned to a separated source. Smart slicing combines transient candidates with a musical subdivision fallback and supports zero-crossing snapping. Boundary fades, pitch, granular stretch, filter and envelope controls are applied by the voice renderer.

## Offline model

The CPU ONNX inference path runs the fixed-length HTDemucs graph at 44.1 kHz in overlapping chunks of 343,980 samples. The input is converted to stereo if necessary. Output chunks are weighted and combined, then resampled to the original source rate. Each generated stem has its own audio and waveform analysis data. The original signal remains available alongside the stems.

## Host state and portability

State format version 4 serializes pad parameters, the global Mono pads setting, embedded original audio, generated full-track stems or an excerpt and its offset, source assignment, stem focus and mixer settings. The reader also accepts versions 1 through 3. The state format is used by the host and by `.chop` preset files. Large samples increase project size, so the importer and separation engine enforce sample-count limits.

The model processes the full source through overlapping windows at 44.1 kHz, keeping sequential resampler history and only the overlap tails in temporary audio buffers. Finalized output is written directly into full-length stereo stems at the original sample rate. Exact-silent model chunks are emitted as silence. Previously saved excerpt-only projects remain readable and can be upgraded by clicking a stem button or Split stems. The Beat kit worker ranks an approximately 64-beat passage by signal activity and transient density, then uses energy envelopes, onset timing, low/mid/high drum spectral balance, and phrase length to rank non-overlapping samples within that passage of each full-length stem. Pad offsets are absolute positions in the full stem timeline. These are deterministic musical heuristics applied to the AI model outputs.

Original-mix pads play the untouched original audio when all stem mixer controls are neutral. With full-length stems available and a stem mute, solo, or gain change, original-mix pads read and mix the aligned stem samples at their existing playback positions.

## Compatibility

Windows x64 is the validated build platform. The FL Studio workflow, additional DAW compatibility, Apple builds and musical quality benchmarking are the next validation areas.
