# Enhancement roadmap

Routine implementation approved in the studio activation request. See [initial audit](../reports/audits/initial-audit.md) for acceptance criteria, dependencies, risks and owners. Changes requiring specific creative, compatibility, licensing or architectural decisions still require founder approval.

- P0 Finite audio/state validation, transactional restore and worker recovery implemented. Remaining work is maximum-size memory/RSS and allocation-failure stress testing.
- P1 Regression matrix, dropped gate-release reconciliation and initial callback optimization implemented and validated. Remaining work includes voice stealing, aliasing, stem transitions, callback allocation/host profiling and GUI CPU.
- P2 Import/preset/export failure feedback and safer preset replacement implemented. Remaining work includes edit recovery, accessibility, meter calibration and interactive failure-path validation.
- Product enhancement: full-audio audition and revised graphite controls are implemented in the current development build. Preview is independent of chop assignments and pad effects.
- P3 Research automation, beat-kit accuracy, pitch/stretch and presets; approve sound and mapping decisions first.
- P4 Establish licensing, package provenance, DAW matrix and release readiness.

Sequence P0 and test coverage first; benchmark before DSP or interface refinements. Track implementation and validation in [TASKS.md](TASKS.md).

The stability cycle report records implementation, validation and remaining requirements. Continue with memory stress and targeted profiling before seeking approval for intended sound changes. [Engineering report](../reports/audits/stability-cycle-engineering-report.md).
