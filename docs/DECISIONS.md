# Technical decisions

- Keep existing C++17/JUCE architecture and established plugin identity. No production changes during setup.
- Use native .codex/agents TOML and .agents/skills SKILL.md. Set max_threads=3, documented legacy alias for spawned-agent cap; plus CTO gives four concurrent active threads. No model override or unrecognized permissions field. Agents inherit parent permissions, so reviewer read-only behavior is instructed, not independently sandboxed.
- Preserve lower-case architecture.md and validation.md (Windows case-insensitive paths).
- Use standard-library Python fixture tools and existing smoke/pluginval rather than installing new tools.
- Obtain roadmap approval before production changes.
- Studio activation authorizes routine stability work. Keep plugin identifiers and the existing v4 writer/v1–4 reader. Preflight complete payloads before allocations, preserve the 48-million-frame source limit, and limit serialized state to 1,921,048,576 bytes. Align import, state and separation rates at 8–384 kHz; reject non-finite values and absolute sample magnitudes above 1e12 before analysis. The rate restriction is stricter than the former WAV import path.
- Bound UI gate-release reconciliation with atomic per-pad overflow markers; overload can coalesce repeated releases. Keep control work outside the audio thread.
- Retain existing DSP equations while hoisting invariant renderer calculations. Timing is measured by an offline callback harness; a separate allocation instrument and host stress test are still required. Approval remains required for intended sound, compatibility or major architectural changes.
