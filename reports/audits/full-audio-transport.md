# Full-audio transport and interface refresh

Date: 2027-01-02. Development build, based on v0.3.3 (2d9725d). No new release published.

## Objective

Founder requested an enhanced look and the ability to play the entire audio without chopping. The CTO coordinated the audio software, UI/UX, QA and independent reviewer roles.

## Implementation

- Processor.cpp/h: whole-file and focused-stem preview, play/pause/stop/seek, linear source-rate conversion and raw unity master stereo output. Bounded atomic requests carry source generation; the callback never dereferences a retained stale source pointer. Valid pad/MIDI panic events interrupt preview at the event frame. Import, focus, source replacement and release clear the transport. Serialized state remains unchanged.
- Editor.cpp/h: waveform transport, prominent amber Play/Pause/Resume control, Stop, separate seek slider, elapsed/total time, state readout, distinct preview cursor and dimmed slice flags during playback. Focus resets synchronously before actions. Stop can cancel pending play when callbacks are suspended. Timeline labels show centiseconds when zoomed into shorter regions.
- StudioTheme.cpp/h: graphite colors, clearer control edges, higher contrast labels, refined dial finish and dedicated primary/seek control styling.
- Tests/Smoke.cpp: raw mono/stereo playback over boundaries at different source rates, variable blocks, master routing, pause/resume/seek/stop/end, stem playback bypassing pad/mixer effects, malformed/invalid requests, byte-identical saved state, stale-source replacement, MIDI panic and pad interruption at an exact offset, and resource reset.

## Validation

- MSVC Release VST3, standalone, and smoke targets built successfully. [Build log](../testing/full-audio-transport/final-build.log)
- CTest passed both suites (0.36 s), including the 210-case existing render matrix and new preview assertions. [CTest XML](../testing/full-audio-transport/ctest.xml)
- Pluginval strictness 5 passed. [Pluginval log](../testing/full-audio-transport/pluginval.txt)
- Automated layout checks passed at 1000x700, 1200x760 and 1800x1100. [Native editor screenshot](../testing/full-audio-transport/editor-preview-final.png), captured with the synthetic smoke fixture.
- 30-second HTDemucs synthetic AI smoke passed in 38.3444 s, aligned finite stereo stems, reconstruction RMS error 0.681193, stem pad and state restoration checks. [AI smoke](../testing/full-audio-transport/ai.log)
- Independent read-only review found UI focus-change/queued-stop and MIDI panic issues, fixed and re-reviewed. No outstanding Critical/High or release-blocking Medium findings. Reviewer also checked final timeline label precision and status-variable refactor.

## Limitations and next action

Preview playback depends on an active audio callback; some DAWs suspend instruments while stopped. Transport entry/exit is abrupt at the requested frame, with linear interpolation and integer-frame cue resume; click prevention and anti-alias quality tests remain future work. Actual human audition, interactive DAW validation, DPI/screen-reader testing and release approval remain pending. The existing v0.3.3 GitHub installer and installed copies were not modified by this feature cycle.
