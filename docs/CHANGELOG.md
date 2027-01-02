# Engineering changelog

## v0.3.4 — Full-audio transport and visual refresh (2027-01-02)
- Add whole-file and focused-stem audition, play/pause/resume, stop, seek, elapsed/total time, and a distinct waveform cursor without changing chop assignments or preset serialization.
- Coordinate preview and pad playback, including sample-accurate MIDI interruption and all-sound-off; use a bounded request mailbox and snapshot-safe source rendering.
- Refine the graphite palette, contrast, rotary caps and primary transport controls; preserve existing layout and stem-color identity.

## Stability and performance cycle (2027-01-01, development)
- Reject non-finite and extreme audio samples, preflight serialized state, retain versions 1–4, and recover background import/separation failures without replacing the valid project.
- Preserve dropped UI gate releases on queue overload. Safer preset file replacement and clearer import/preset/export failure feedback.
- Added 210-case offline render regression matrix, malformed input/recovery tests, both-channel stem checks and 36-scenario offline callback benchmark.
- Share stereo grain calculations, hoist drive normalization, skip disabled filter coefficient work and empty render segments. Existing DSP equations and plugin identity retained.
- Rebuild and validation evidence in [engineering report](../reports/audits/stability-cycle-engineering-report.md). No version increment or release distribution.

## Studio setup (2027-01-01)
- Added project-local agent and skill configuration, engineering standards, project memory, audit and validation tooling.
- Rebuilt existing Release targets and ran baseline tests; see reports/testing and initial audit.
- No changes to production code or version. Existing release history and historical validation in README and docs/validation.md.
