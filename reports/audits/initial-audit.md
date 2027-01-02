# Initial engineering audit — Chop Station 0.3.2

## Scope and verification

CTO coordinated three actual independent spawned agents: DSP/performance, UI/producer, and independent QA/release/review. Each performed read-only source review, reported objectives, findings, affected lines, risks and recommendations; no files were modified by the agents and none claimed listening or test execution. CTO built and tested the project. Initial Git status clean; production files unchanged. Native agent configuration (nine custom files) and skills discovered by installed Codex CLI 0.180.0-alpha.5.1; see ../testing/codex-discovery.json. Current thread uses the available generic spawn API with role-specific prompts; separate ephemeral read-only CLI test successfully invoked the configured code-reviewer after an initial thread-context error. Reviewer confirmed its role and read-only behavior; see ../testing/custom-agent-invocation.jsonl.

## Fresh baseline

| Check | Result |
|---|---|
| Windows Release build (VS 2022, local CMake) | VST3, Standalone and Smoke targets exit 0 |
| CTest | 1/1 passed, 0.23 s |
| pluginval strictness 5 | SUCCESS, exit 0, VST3 0.3.2 |
| AI smoke (30 s synthetic fixture) | Exit 0, 46.4507 s, four aligned stems, state restore, stem mixing, layouts |
| Synthetic stem-sum relative RMS error | 0.66779; this fixture is an impulse train and cannot establish musical isolation |
| Fixture utility | deterministic PCM16 sine/silence metrics generated; no plugin render adapter yet |

Logs are in ../testing/. The AI finite-sample check only checks the first channel in current test source; broader coverage remains pending. No actual listening conducted. Historic results and prior DAW gaps in ../../docs/validation.md. Local pluginval, CMake/CTest, Python 3.11, ONNX/model, Inno Setup available. Python NumPy, SciPy, Pedalboard and matplotlib absent; no installations performed. No separate DAW sessions or macOS environment verified.

## Prioritized recommendations

Severity describes static inspection risk; findings have not all been independently reproduced. Scope references reflect existing source at baseline.

| ID / priority / severity | Finding and technical justification | Owner / files | Complexity / dependency | Benefit / risk | Acceptance |
|---|---|---|---|---|---|
| 01 P0 High | Float import, state and ONNX output may propagate NaN/Inf into render | Audio/DSP + QA; Processor.cpp:117–123, 603–615, StemSeparation.cpp:238–253 | M; input policy | Finite DSP; possible rejection of invalid older data | Malformed WAV/state/model fixtures rejected or sanitized; valid v1–4 restore, finite output |
| 02 P0 High | Long source and four full stereo stems can require ~1.92 GB before analysis, model, serialization and copies; preset reads whole file | Audio + QA; Processor.cpp:542–569,603–615, Editor.cpp:96, StemSeparation.cpp:203–214 | L; define memory budget | Reduce OOM crashes; careful limits preserve valid large files | Stress peak RSS, truncated and oversized state preserve prior data; documented limits |
| 03 P0 High | Import worker exceptions can escape or leave busy status | Audio; Processor.cpp:98–133 | M; failure fixtures | Safe recovery; error path may alter UI status | Inject decoding/analysis/allocation error, no crash/stuck busy, next import succeeds |
| 04 P1 Medium | Smoke covers narrow rate/block matrix; AI checks left channel only and partial-stem dereference risk | QA; Tests/Smoke.cpp:75–158,172–180,232–241, CMakeLists.txt:75–81 | M; fixtures, baseline | Catch regressions; slow AI cost | Fast matrix and separate AI tests, both channels, all missing stems guarded, JSON results |
| 05 P1 High | Bounded UI queue drops release; oldest voice steals abruptly | Audio/DSP; Processor.cpp:298–303,324–325,335–338 | M; matrix | Avoid held gate and clicks; fade behavior | Overflow while host paused then resume, no stuck gate, bounded work and fade test |
| 06 P1 High | Linear pitch-up interpolation and tanh drive can alias | DSP; Processor.cpp:330,363–407 | L; approved sound change, rate matrix | Cleaner high frequencies; CPU/sound tradeoff | Sweep FFT at 44.1/48/96 kHz, quantify alias/THD and CPU vs baseline |
| 07 P1 Medium | Stem gain/mute/solo jumps at block boundaries | DSP; Editor.cpp:79–81, Processor.cpp:341–348,421 | M; approved intended sound | Fewer discontinuities; transition timing | Sustained tone switching has bounded ramp, unchanged neutral sound |
| 08 P1 Medium | Per-sample tanh/fmod/cos and repeated zero-length renders; no callback profile | Performance; Processor.cpp:377–407,464–467 | M; instrumentation | Lower CPU; numerical differences | Profile 1/16/32 voices, rates/blocks, p50/p95/p99/max deadlines and zero RT allocations |
| 09 P2 Medium | Full-editor repaint at 60Hz, repeated pad waveform scans and path allocation | UI/performance; Editor.cpp:20–40,146,186,403–419,455–525 | M; profile | Lower GUI CPU; cache invalidation risk | Measured improvement on long sample, identical visuals and interaction |
| 10 P2 Medium | Operation feedback can hide failed imports with previous sample displayed | UI/audio; Editor.cpp:85–97,327–332, Processor.cpp:99–132 | M; P0 recovery | Clear recovery; avoid clutter | Invalid import/preset/export clearly explains failure, preserves current state |
| 11 P2 Medium | Pad/marker controls lack accessible keyboard interactions | UI; Editor.cpp:455–605, Editor.h:12–20 | M; interaction design | Accessible workflow; focus regressions | Keyboard audition/edit, screen reader names, 100/150/200% DPI, MIDI unchanged |
| 12 P2 Medium | Beat Kit, rechop and stem focus can replace edited assignments | UI/producer; Editor.cpp:54,63,102–107,150,540–573, Processor.cpp:68–87 | M; undo design | Protect creative work; memory cost | Cancel/undo restores edits and parameters, old preset compatibility |
| 13 P2 Low | Meters saturate at 0 dB, little numeric stem gain feedback | UI; Editor.cpp:295–305,74–76 | S; calibration | Readable clipping cues; visual density | Known -54/-18/-6/0/+3 dB test levels, peak hold and clear clip |
| 14 P3 Medium | No registered host parameters or APVTS observed; custom pad state only | Audio/DSP/QA; Processor.h:45–96, Processor.cpp:9–17, Editor.cpp:126–144 | L; owner approves stable IDs, mapping, migration | DAW automation; recall/sound risk | Documented stable IDs, automation smoothing across blocks, old presets restore |
| 15 P3 Medium | Tempo/key/kit accuracy and stretch musical quality unquantified | Research/producer/DSP; SliceAnalysis.cpp, Processor.cpp:142 | L; reference data and sound approval | More playable kits; moving cuts may change workflow | Known ground-truth fixtures, timing and precision/recall, actual licensed listening notes |
| 16 P4 High | Project license not selected; packaging version duplicated and stale assets possible | Release; README.md:126, CMakeLists.txt:50–73, scripts/build-windows-installer.ps1:37–50, installer/ChopStation.iss:2,42 | M; owner licensing decision, clean builds | Commercial confidence; distribution constrained | License rights documented; version/hash manifest and clean VM install/uninstall |
| 17 P4 Medium | DAW and platform matrix incomplete; host tail 0.1s may underspecify release | QA/release; docs/validation.md, Processor.h:60 | L; host access | Reliable recall and routing; host differences | FL scan/playback/mixer/drag-out/recall, tail tests; other host/OS evidence recorded |

## Product and commercial assessment

Core feature set is viable and differentiates with integrated offline stems and beat-kit generation. Graphite editor, pad workflow and embedded presets are valuable. Current smoke and validator baseline support development confidence; robustness, musical quality, host coverage and license/provenance remain release gates. No commercial-ready claim. Prioritize P0 with regression testing, then measurable P1 changes, P2 workflow, P3 research and P4 validation. Founder approval required before production changes.
