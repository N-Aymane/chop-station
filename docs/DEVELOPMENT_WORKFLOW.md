# Development workflow

1. CTO clarifies scope, researches relevant requirements and defines acceptance criteria.
2. Inspect Git status and record baseline. Assign exclusive file scopes and dependencies to specialists. At most three spawned agents plus CTO; conflicting files are edited sequentially, or isolated worktrees with explicit integration.
3. Implement in approved scope, integrate, compile, test, measure audio and performance, then ask independent reviewer for Critical/High/Medium/Low findings with file lines.
4. Fix/retest; limit repeated repair attempts to three before reporting unresolved blockers. Record all outcomes, including skips and unknowns.
5. Update architecture, decisions, tasks, changelog and reports. Prepare candidate locally with reproducible artifact hashes and licenses, seek owner approval prior to publishing.

Every agent reports objective, findings, files, decisions, test commands/results, remaining issues and next actions. Users can launch a fresh Codex session in this repository and ask CTO to delegate a specific roadmap task. Custom agent and skill paths follow official Codex documentation: https://developers.openai.com/codex/multi-agent and https://developers.openai.com/codex/skills. Reviewer uses read-only instructions because custom agents inherit the parent sandbox. Models inherit parent defaults. Project configuration requires trusted repo and may need restart. No autonomous background daemon is installed.