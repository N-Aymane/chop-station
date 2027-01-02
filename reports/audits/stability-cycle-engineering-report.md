# Consolidated engineering report — stability and performance cycle

Date: 2027-01-01 | Product: Chop Station 0.3.2 | Base Git revision: 1712cf0 | Development build, unpublished

## Executive summary

The studio activation cycle delivered routine P0 stability fixes, P1 regression coverage and a measured renderer optimization, and P2 operation feedback. The existing C++17/JUCE architecture, plugin identifiers and state format were preserved. This report covers the first implementation cycle and final verification of the optimized build. It does not certify commercial release readiness.

## Team execution

| Role | Objective and outcome |
|---|---|
| CTO | Recovered project context, assigned mutually exclusive file ownership, integrated fixes, implemented editor file safety/feedback, compiled and ran validations, checked performance and documented results. |
| Audio software engineer | Updated Processor.cpp/h to validate import and state, handle job cancellation and exceptions, preflight payloads, safely publish completed state and reconcile dropped gate releases. |
| DSP engineer | Updated StemSeparation.cpp to validate source, resampling and model output, retain alignment and reject invalid samples prior to publication. |
| QA engineer | Updated Tests/Smoke.cpp and CMakeLists.txt with regression matrix, malformed fixtures, AI checks, gate overflow and offline benchmark. |
| Performance engineer | Optimized Processor.cpp renderer calculations without changing the DSP equations; no dependencies, locks or callback allocations added by those changes. |
| Independent code reviewer | Read-only review of initial and optimized changes; identified unsafe preset overwrite and stem worker race, then verified the fixes. Reviewed queue reconciliation and hoisted calculations. |

Actual subagents executed specialist work and independent reviews. They did not claim to have run tests they had not executed. CTO ran all build and test commands.

## Implemented improvements

| Audit item | File / change | Validation / status |
|---|---|---|
| 01 | Processor.cpp:13, 110, 721 and StemSeparation.cpp:49, 254, 268, 298 — reject non-finite and extreme samples, validate rates, model format/shape and decoded/resampled output | Malformed WAV/state and invalid stem input regressions passed; AI confirms finite stereo output. |
| 02 | Processor.cpp:665, 721 and Editor.cpp:48, 118 — bounded, complete-payload preflight and transactional preset replacement | v1–4 and malformed/truncated/oversized state checks passed. Maximum physical memory stress remains pending. |
| 03 | Processor.cpp:110, 196 — worker startup, generation and failure recovery, prior state preservation | Invalid import and subsequent valid import passed; synthetic long separation and cancellation logic reviewed. Physical allocation failures remain untested. |
| 04 | Tests/Smoke.cpp:113, 216, 263; CMakeLists.txt — 210 cases plus state/AI regression checks | Both final CTest suites passed. |
| 05 (partial) | Processor.cpp:380, 566 — dropped UI gate releases reconciled at bounded queue write sequence | Overflow, retrigger and normal release passed. Voice-steal fades deferred. |
| 08 (partial) | Processor.cpp:426; Tests/Smoke.cpp:289 — redundant stereo grain math/drive normalization/filter setup/empty renders removed; benchmark added | All 36 workloads verified; measured deadline miss resolved in both optimized runs. Allocation/host/remix/GUI instrumentation remains pending. |
| 10 (partial) | Editor.cpp:48, 118, 398 — preset save temporary file check, readable preset/import/export failure feedback | Compiled, UI layout regression passed; independent review. Real interactive failure-dialog and disk-full tests remain open. |

Compatibility detail: import, restore and separation now share the explicit 8–384 kHz sample-rate bounds. The earlier WAV import path accepted arbitrary positive sample rates. The maximum supported 48M frames/channel, v4 writer and v1–4 reader remain. State payload limit is 1,921,048,576 bytes, including five maximum stereo buffers and metadata. Valid ordinary above-unity samples are retained. NaN/Inf and absolute values above 1e12 are rejected before analysis. The old upper limit can still require substantial RAM with overlapping copies and model buffers, so physical OOM behavior is not proven.

## Build and tests

Build: local CMake + VS 2022 MSBuild 17.14.60 Release, Windows x64. JUCE 8.0.12, packaged ONNX Runtime 1.23.2. The initial and optimized VST3, standalone and smoke builds completed successfully. Existing deprecated JUCE AudioFormat::createWriterFor usage emits C4996 in Processor.cpp and the legacy smoke fixture. No compile errors. No changes to plugin manufacturer/code, bundle ID or version.

| Final optimized validation | Observed result |
|---|---|
| CTest ChopStationSmoke | PASS (0.44 s) |
| CTest ChopStationRegressionMatrix | PASS (0.23 s; 210 render cases and additional malformed/state/overflow checks) |
| pluginval strictness 5 | SUCCESS, exit 0 |
| Synthetic MP3 import | PASS, 46,080 decoded frames at 44.1 kHz |
| 30 s HTDemucs synthetic impulse fixture | PASS, 41.528 s; aligned finite stereo stems and embedded state restoration |
| 310 s full-stem separation | PASS, 76.34 s wall time; four finite, aligned full-length stereo stems, source start/end content and Beat Kit reuse |
| Callback benchmark | PASS, 36/36 verified in each of two optimized runs |
| Independent code review | No unresolved Critical or High defects in the reviewed changes; see dispositions below |

The 30-second stereo stem-sum RMS error is 0.681193 before and after the renderer optimization. The initial studio baseline used a left-channel-only calculation, so its 0.66779 is a differently scoped metric. This synthetic impulse test measures reconstruction, not musical isolation or an audition. No listening tests or bitwise output equivalence tests were conducted.

Final evidence: [CTest XML](../testing/stability-cycle/final-ctest.xml), [pluginval](../testing/stability-cycle/final-pluginval.txt), [MP3](../testing/stability-cycle/final-mp3.log), [AI smoke](../testing/stability-cycle/final-ai.log), [full stems](../testing/stability-cycle/final-full-stems.log), [optimized build](../testing/stability-cycle/optimized-build.log), [smoke build](../testing/stability-cycle/optimized-smoke-build.log).

Commands from the repository root (Windows PowerShell):

- Local cmake.exe --build build --config Release --target ChopStation_VST3 ChopStation_Standalone ChopStationSmoke --parallel 1 -- /nr:false /p:MultiProcessorCompilation=true /p:CL_MPCount=6 (optimized build split into application targets and smoke).
- Local ctest.exe --test-dir build -C Release --output-on-failure --output-junit reports/testing/stability-cycle/final-ctest.xml (absolute XML path was supplied).
- Local pluginval.exe --validate <built VST3 bundle> --strictness-level 5 --output-dir <report directory> --output-filename final-pluginval.txt.
- build/Release/ChopStationSmoke.exe --mp3 <build/validation/mp3-test-tone.mp3>, --ai <packaged htdemucs.onnx>, --full-stems <packaged htdemucs.onnx>, --benchmark.

## Comparative performance

Machine: Intel Core i5-11400H, 12 logical processors, Windows x64, Release build. The offline harness compares the stability renderer before optimization against the optimized renderer. Both use a 10-second 48 kHz stereo synthetic sine source (220/330 Hz), 1/16/32 voices, rates 44.1/48/96 kHz, 64/512-frame blocks, default or simultaneous drive/stretch (36 combinations). Each scenario warms up for 16 blocks and measures 256 callbacks; verification checks voice activity and finite non-silent final audio. Clock measurement excludes setup. CPU scheduling, host jitter, frequency variation and other activity can affect tails. These are callback wall-clock measurements, without direct allocation instrumentation or musical audition.

Most demanding measured deadline ratio (96 kHz, 512 frames, 32 voices, drive/stretch), in microseconds unless indicated:

| Metric | Baseline | Optimized | Optimized repeat |
|---|---:|---:|---:|
| p50 | 1543.0 | 851.7 | 842.5 |
| p95 | 3054.3 | 2359.2 | 2568.6 |
| p99 | 4990.3 | 4656.0 | 4729.7 |
| Maximum | 6603.1 | 4818.6 | 4875.3 |
| Deadline | 5333.3 | 5333.3 | 5333.3 |
| Maximum / deadline | 123.8% | 90.3% | 91.4% |
| Scenarios exceeding maximum deadline | 1/36 | 0/36 | 0/36 |

Median p50 reduction across 18 drive/stretch scenarios was 42.40% and 40.91% in the two optimized runs (16/18 and 18/18 improved). The heaviest deadline-ratio scenario's median fell 44.80% and 45.40%. Default-workload medians varied (-2.35% and +10.85% reduction, 9/18 and 11/18 improved); no uniform speedup is claimed. Both optimized runs had zero measured deadline-exceeding scenarios, but this does not guarantee deadlines in real DAWs or prove statistical significance. No DSP sound changes are intended; equation-level independent review and functional tests support behavioral preservation, not bit-for-bit equivalence.

[Baseline](../performance/stability-cycle-callback.csv) · [Optimized](../performance/stability-cycle-callback-optimized.csv) · [Repeat](../performance/stability-cycle-callback-optimized-repeat.csv) · [All 36 scenario comparison](../performance/stability-cycle-comparison.csv).

## Independent review dispositions

- HIGH: JUCE preset replacement could overwrite the existing file after a partial write. Fixed by checked temporary write, flush/status and exact-size verification before target replacement. Reviewed again.
- MEDIUM: stem job startup/cancellation race and scheduling failure could leave separating state stuck. Fixed with transactional state/status locking, generation-checked completion and scheduling failure cleanup. Reviewed again.
- MEDIUM: smoke test could dereference missing restored audio. Added precondition guard and incomplete-stem protection.
- LOW: document the former WAV importer accepting any positive sample rate; new 8–384 kHz bounds align with existing state/stem limits.
- LOW: repeated releases can coalesce under queue saturation. Ordinary SPSC event order is preserved; no new callback locks or allocations were introduced in the reviewed paths. The renderer optimization was separately reviewed with no regression found.
- Pending scope: physical memory exhaustion, allocation instrumentation, interactive preset write failure/disk-full, host scheduling and DAW compatibility are unverified. Existing release-readiness audit items are still open.

## Next roadmap work

1. P0 02/03 — Maximum-length peak RSS and actual allocation-failure recovery, including state recall while prior content is still alive.
2. P1 05–08 / P2 09 — Profile remix and GUI workloads, instrument real-time allocations and host callback timing; obtain intended-sound approval for voice-steal fades, anti-aliasing and stem transitions.
3. P2 11–13 — Keyboard/accessibility, edit recovery and calibrated meter improvements with interactive tests.
4. P3 — Host automation design, mapped parameter identities, musical quality and presets under founder creative approval.
5. P4 — Licensing decision, artifact provenance, package clean-VM and DAW/platform compatibility. No distribution until founder approval.

Local development binaries have a [SHA-256 manifest](../releases/stability-cycle-development-artifacts.json). They are development artifacts only. Source changes are present in the working tree and no installer, release version or publication was produced.

The current task register and technical documentation have been updated. The final long-stem test passed and this stability and performance cycle is complete.
