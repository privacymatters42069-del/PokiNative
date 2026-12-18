# Copilot SDK Instructions for PokiNative

**All Copilot agents must follow the unified agent rules first:**
- **Primary source:** [.github/AGENT-RULES.md](.github/AGENT-RULES.md) — canonical rules for all AI agents (Copilot, Claude, and others)
- **Specific to this repository:** [CLAUDE.md](../CLAUDE.md) — read at session start

The unified agent rules merge Copilot SDK rules, Claude rules, and project-specific conventions into one authoritative source. These instructions are retained for historical reference and direct link compatibility.

---

## Quick Reference for Copilot

### Session Startup
At the start of every session, read:
1. [docs/roadmap.md](../docs/roadmap.md) — project goals
2. [docs/progress.md](../docs/progress.md) — current status and next steps

**Skip big reads:** `docs/progress.md` is about 470 KB. Read only the top entries (use `view_range`), never the whole file; use `grep` for older topics.

### Critical Boundaries
- **Game content:** Never in this public repo. Keys in `config.local.toml` only. Never print key values or game bytes.
- **Generated code:** Never edit by hand; change the generator.
- **Code changes:** Precise, focused, complete. Preserve existing behavior.

### Before Commit
```
python tools/check_content.py --staged
```

### Before Launcher Release
```
python tools/check_launcher.py
# Then complete docs/launcher-checks.md
```

### Documentation
- Update `docs/progress.md` with files changed, behavior changed, verification, limitations, next step
- Use GitHub Desktop Summary and Description for commit readiness
- Write clear, non-vague completion notes

### Code Standards
- Follow existing formatting, naming, directory structure
- Reuse only MIT, BSD, ISC, zlib, Apache-2.0 licensed code
- Comment only for non-obvious behavior and why it exists
- Python 3.14+; prefer `compression.zstd` over third-party packages

### Launcher Changes
- Review and apply changes to **both** Windows and Linux launchers when applicable
- Note if a change is platform-specific and why

---

## Historical Context (See AGENT-RULES.md for Full Details)

### Project
PokiNative statically recompiles the Nintendo Switch ARM64 code of *Pokémon Scarlet & Violet* into a native Windows x86-64 executable, with an experimental Linux build and Vulkan renderer.

Main technologies: C and generated C, C++, Python, C#/.NET, Vulkan, and GitHub Actions.

### Communication and Work
- Always respond in English; keep explanations concise and actionable
- The maintainer is a beginner and uses Windows; explain commands one at a time
- Make focused changes that address the request; preserve existing behavior
- When changing launcher behavior or UI, review both Windows and Linux launchers
- Update directly related documentation and record decisions in `docs/progress.md`
- Do not use vague completion notes without saying what changed and how it was verified
- Do not modify build workflows, release scripts, or configuration files unless explicitly requested
- When work is ready for GitHub Desktop, provide a summary and description covering changed files, behavior, verification, and remaining limitations

### Game-Content Boundary
This is a public repository and must never contain game content.

- The maintainer's game and key paths are in ignored `config.local.toml`; tools may read keys locally, but key values must never appear in output, logs, commands, or files
- Extracted and generated content belongs only under ignored `game/`, `build/`, or `generated/` directories
- Every file emitted by the code generator must carry the `GENERATED_MARKER` recognized by `tools/check_content.py`
- Tools intended for the maintainer must print useful reports (versions, hashes, sizes, counts, addresses, symbol names, or errors), never game bytes or key values
- Never commit build artifacts, temporary files, caches, or bytecode such as `__pycache__/`, `*.pyc`, or `build/`

### Code and Third-Party Material
- Generated C is never edited by hand; change its generator instead (uses Clang and GNU extensions; MSVC `cl.exe` cannot build it)
- Reuse only MIT-, BSD-, ISC-, zlib-, or Apache-2.0-licensed code; keep its license header and add its upstream commit to `THIRD_PARTY_NOTICES.md`
- GPL projects such as yuzu or suyu may be read for behavioral reference; write original code rather than copying from them
- Put upstream reference checkouts in ignored `refs/`, never in the public repository
- Follow existing formatting, naming, and directory structure; prefer clear, maintainable code over clever shortcuts; add comments only to explain non-obvious behavior and why it exists

### Writing and Commits
- Keep code, comments, commit messages, `CLAUDE.md`, `README.md`, `docs/roadmap.md`, and `docs/progress.md` in English (historical German log through 2026-11-08 remains in `docs/progress-archive-de.md`)
- Guides for the maintainer, including `docs/setup-windows.md`, `docs/launcher.md`, and `docs/launcher-checks.md`, must be in English
- Commit messages are plain sentences without type prefixes
