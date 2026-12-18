# PokiNative — Claude AI Agent Rules

Follow the **unified agent rules** in [.github/AGENT-RULES.md](.github/AGENT-RULES.md). This is the canonical source for all AI agents (Copilot, Claude, and others) on this repository.

**At the start of every session, read:**
1. [docs/roadmap.md](docs/roadmap.md) — project goals and direction
2. The recent entries at the top of [docs/progress.md](docs/progress.md) — current status, decisions, and next steps

Older entries are in [docs/progress-archive.md](docs/progress-archive.md). Search the archive only when a specific historical topic is relevant; never read it in full.

---

## Key Rules Summary

### Critical Boundaries
- **Game content:** Public repo. Never include game files, keys, or extracted content. Keys in `config.local.toml` only. Never print key values.
- **Generated code:** Never edit by hand; change the generator.
- **Code changes:** Precise, focused, complete. Preserve existing behavior. Don't change anything beyond what's requested.

### Before Committing
```bash
python tools/check_content.py --staged
```

### Before Launcher Release
```bash
python tools/check_launcher.py
# Then complete docs/launcher-checks.md
```

### Documentation and Progress
- **Always update** `docs/progress.md` with:
  - Files changed
  - Behavior changed
  - How changes were verified
  - Any limitations
  - Exact next step
- Provide GitHub Desktop Summary and Description when work is ready
- Write clear, specific completion notes (never vague like "fixed" or "updated")

### Code Standards
- Python 3.14+ required
- Prefer `compression.zstd` over third-party packages
- Follow existing formatting and naming
- Reuse only MIT, BSD, ISC, zlib, Apache-2.0 licensed code
- Comment only for non-obvious behavior
- Use `python tools/check_compile.py` for syntax validation

### Launcher Changes
- Review and apply changes to **both** Windows and Linux launchers when applicable
- Note if platform-specific and why

### Communication
- Respond in English; concise and actionable
- Explain commands one at a time
- For ambiguous requirements, use `ask_user` to gather clarification

---

**Full rules:** [.github/AGENT-RULES.md](.github/AGENT-RULES.md)
