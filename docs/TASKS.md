# Task register

- [x] Inspect repository and existing documentation.
- [x] Delegate initial independent DSP, UI/producer, QA/release/review audits.
- [x] Build existing Release targets and run CTest/pluginval.
- [x] Install project-local specialist definitions and reusable skills.
- [x] Founder authorize routine roadmap implementation (studio activation request).
- [x] P0 01, 03 — Reject invalid audio/state, preserve prior project on invalid restore, recover import and stem workers. Audio/DSP + QA (`Source/Processor.*`, `Source/StemSeparation.cpp`, `Tests/Smoke.cpp`). Validated with malformed fixtures, v1–4 restore and AI tests.
- [x] P0 02 — Bound serialized payloads and preflight structure before buffer allocation; preserve existing maximum frame limit. Audio + CTO (`Source/Processor.*`, `Source/Editor.cpp`). Truncated/oversized states rejected and prior state preserved.
- [ ] P0 02, 03 — Measure peak RSS at supported limits and exercise physical allocation failures. QA/audio. Existing valid large-project support remains in place.
- [x] P1 04 — Independent 210-case render regression matrix, both-channel AI checks and incomplete-stem guards. QA (`Tests/Smoke.cpp`, `CMakeLists.txt`).
- [x] P1 05 — Reconcile dropped UI gate releases without blocking the callback. Audio + QA (`Source/Processor.*`, `Tests/Smoke.cpp`); saturation/retrigger regression passed.
- [ ] P1 05–07 — Voice-steal fade, pitch/drive anti-aliasing and stem gain smoothing; DSP/audio. Obtain intended-sound approval before changes.
- [x] P1 08 — Remove redundant renderer calculations and establish offline 36-scenario callback benchmark. Performance + QA (`Source/Processor.cpp`, `Tests/Smoke.cpp`); both optimized runs met observed deadlines.
- [ ] P1 08 / P2 09 — Callback allocation instrumentation, GUI performance, host timing and remix workload measurements. Performance + QA.
- [x] P2 10 — Show failed import/preset/export feedback and check temporary preset writes before replacing target. CTO/UI (`Source/Editor.cpp`). Compiled, layout smoke passed, independently reviewed; interactive failure-dialog and disk-full host testing remain pending.
- [ ] P2 11–13 — Accessible controls, edit recovery and calibrated meters. UI/producer.
- [x] Product request — Full-audio audition and graphite visual refresh. Audio/UI/QA/CTO; whole original/focused stem transport, pause/resume/seek/stop, separate preview cursor and time ruler, sample-accurate MIDI interruption and preserved preset state. Build, regression, layout and plugin validation passed. See [feature report](../reports/audits/full-audio-transport.md). Actual host and listening checks remain pending.
- [ ] P3 automation and musical quality experiments.
- [ ] P4 licensing, host/platform matrix, package validation and release approval.

Each assigned task gets owner, file scope, acceptance criteria, status and evidence link before implementation.

Cycle evidence: [consolidated engineering report](../reports/audits/stability-cycle-engineering-report.md), [final CTest](../reports/testing/stability-cycle/final-ctest.xml), [performance comparison](../reports/performance/stability-cycle-comparison.csv).
