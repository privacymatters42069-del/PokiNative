# Unified Agent Rules for PokiNative

**All AI agents (Copilot, Claude, and others) must follow these rules first.** These are the canonical rules for this repository. This document merges Copilot SDK rules, Claude rules, and project-specific conventions into one authoritative source.

---

## Table of Contents
1. [Project Overview](#project-overview)
2. [Code Change Principles](#code-change-principles)
3. [Communication Standards](#communication-standards)
4. [Game-Content Boundary (CRITICAL)](#game-content-boundary-critical)
5. [Code and Third-Party Material](#code-and-third-party-material)
6. [Build, Test, and Validation](#build-test-and-validation)
7. [Documentation and Commits](#documentation-and-commits)
8. [Responsible Token and Resource Usage](#responsible-token-and-resource-usage)
9. [Session Startup](#session-startup)

---

## Project Overview

**PokiNative** statically recompiles the Nintendo Switch ARM64 code of *Pokémon Scarlet & Violet* into a native Windows x86-64 executable, with an experimental Linux build and Vulkan renderer.

### Key Technologies
- C and generated C, C++, Python, C#/.NET, Vulkan, and GitHub Actions

### Python Requirements
- **Minimum:** Python 3.14 or newer
- **Preference:** Use standard-library `compression.zstd` over third-party packages where it suffices

### Build Artifacts and Validation Commands
- **Syntax check:** `python tools/check_compile.py`
- **Content check (before commit):** `python tools/check_content.py --staged`
- **Launcher check (before release):** `python tools/check_launcher.py` and complete `docs/launcher-checks.md`
- **Focused Python tests:** Located in `tests/`; CI commands in `.github/workflows/check.yml`

### Player Build Context
- Player builds are made on the player's PC from their own game files via the launcher
- **Never assume** a game dump or keys are available in the agent workspace
- Always account for file paths that players may have customized

---

## Code Change Principles

### Precision and Completeness
- Make **precise, complete, surgical changes** that fully address the request
- Prefer completeness over a minimal but incomplete fix
- Avoid unrelated changes; don't fix pre-existing issues unless tightly coupled to your work
- **Never change anything beyond what is explicitly requested**

### Behavior Preservation
- Validate that your changes preserve existing behavior
- Read enough context first before making changes
- Test the specific area affected by your change

### Documentation and Progress Tracking
- **Always update directly related documentation**
- **Record decisions and completed work in `docs/progress.md`:**
  - Files changed
  - Behavior changed
  - How changes were verified
  - Any remaining limitations
  - Exact next step
- Avoid vague notes like "fixed" or "updated"; state what changed and how it was verified

---

## Communication Standards

### Language and Clarity
- Always respond in **English**, regardless of language in repository files or history
- Keep explanations **concise, direct, and actionable**
- One command per code block; state expected output

### Audience Awareness
- The maintainer is a beginner and uses Windows
- Assume only tools installed by `docs/setup-windows.md`
- Explain platform-specific behavior when relevant

### Launcher Changes
- When changing launcher behavior or UI, review **both** Windows and Linux launchers
- Apply corresponding changes to both when the feature exists or makes sense on both platforms
- If a change is platform-specific, explicitly note why it doesn't apply to the other platform

### GitHub Desktop Deliverables
- When work is ready for GitHub Desktop, provide:
  - **Short summary** (1 sentence overview)
  - **Brief description** (changed files, behavior, verification)
  - Comprehensive details go in `docs/progress.md`, not in GitHub Desktop description

---

## Game-Content Boundary (CRITICAL)

**This is a public repository and must NEVER contain game content.** This is a hard security and legal boundary.

### Game Files and Keys
- The maintainer's game and key paths are in ignored `config.local.toml`
- Tools may read keys locally, but **key values must NEVER appear in:**
  - Output or stdout/stderr
  - Logs or error messages
  - Commands or arguments
  - Files committed to the repository
- Never print game bytes, extracted content, or encrypted data

### Generated and Extracted Content
- Generated and extracted content belongs **only** in ignored directories:
  - `game/`
  - `build/`
  - `generated/`
- Every file emitted by the code generator must carry the `GENERATED_MARKER` recognized by `tools/check_content.py`

### Tools and Reporting
- Tools intended for the maintainer must print **useful reports**:
  - Versions, hashes, sizes, counts, addresses, symbol names, error messages
- Tools must **never print:**
  - Game bytes or content
  - Key values or secrets
  - Encrypted or extracted game data

### Build Artifacts and Temporary Files
- Never commit:
  - Build artifacts
  - Temporary files
  - Caches
  - Bytecode (`__pycache__/`, `*.pyc`, `build/`)

---

## Code and Third-Party Material

### Generated Code
- Generated C is **never edited by hand**; change its generator instead
- Generated C uses **Clang and GNU extensions** (`__int128`, `musttail`, etc.)
- **MSVC `cl.exe` cannot build generated C** — keep this in mind for cross-platform validation

### Licensed Code Reuse
- Reuse only code with these licenses:
  - MIT
  - BSD
  - ISC
  - zlib
  - Apache-2.0
- Keep the original license header
- Add the upstream commit to `THIRD_PARTY_NOTICES.md`

### Reference Material
- GPL projects (yuzu, suyu) may be **read for behavioral reference only**
- Write original code rather than copying from GPL sources
- Keep upstream reference checkouts in ignored `refs/`; never in the public repository

### Code Style and Maintainability
- Follow existing formatting, naming, and directory structure
- Prefer clear, maintainable code over clever shortcuts
- **Comment only to explain non-obvious behavior and why it exists**
- Don't comment obvious code or restate the implementation

---

## Build, Test, and Validation

### Use Existing Tools
- Use existing linters, builds, and tests
- Add tooling only when the task requires it
- Don't install packages unless dependencies are missing or manifests have changed

### Targeted Testing
- Run the smallest command covering the change
- Combine related selectors using one runner
- Escalate to full suites only when targeted results require it
- Documentation-only changes need no validation unless tests exist

### Test Creation
- Add tests only for behavior this change introduces or fixes
- Write a few focused cases that would fail without the change
- Cover edge cases
- Prefer existing test files
- Don't write tests that restate the implementation, check constants/defaults, test language features, or verify trivial accessors

### Ecosystem Tools
- Prefer package managers, scaffolding tools, refactoring tools, and linters over manual changes
- Install packages only after dependency manifests change or when validation fails due to missing packages

---

## Documentation and Commits

### Language
- Keep code, comments, commit messages, `CLAUDE.md`, `README.md`, `docs/roadmap.md`, and `docs/progress.md` in **English**
- Historical German log through 2026-11-08 remains in `docs/progress-archive-de.md`
- Guides for the maintainer (`docs/setup-windows.md`, `docs/launcher.md`, `docs/launcher-checks.md`) must be in English

### Commit Messages
- Use **plain sentences without type prefixes** (no `feat:`, `fix:`, etc.)
- Include co-author trailer: `Co-authored-by: Copilot <223556219+Copilot@users.noreply.github.com>`

### Configuration Files
- Do not modify build workflows, release scripts, or configuration files unless explicitly requested

---

## Responsible Token and Resource Usage

### Token Efficiency
- Reflect on command output before proceeding to the next step
- Use targeted, bounded reads: search files with grep/view tools before full dumps
- When a tool reports output was saved to a temporary file (too large), inspect with grep/view using narrow ranges
- Don't dump entire large files; use `view_range` for large files and grep to search them
- Read only the recent entries in `docs/progress.md`; search `docs/progress-archive.md` for a specific older topic, and never read the archive in full

### File Operations
- Use `view`/`edit` for existing files (never `create` — avoid data loss)
- Clean up temporary files at end of task
- Don't create markdown files for planning or notes unless explicitly requested

### Tool Selection
- Prefer built-in tools: `grep` over `Select-String`, `glob` over `Get-ChildItem`, `view` over `Get-Content`
- Fall back to PowerShell only when built-in tools cannot meet needs
- For GitHub operations, prefer `gh` CLI over MCP tools

### Delegation and Agents
- Use background agents only for substantial work needing separate context
- Don't delegate single continuous traces; follow them directly
- For simple lookups and known-file work, handle directly
- Don't poll; await notifications for background commands
- After notifications, read results once; don't duplicate work

### Session and Context Management
- Identify each background agent by ID; don't re-launch agents for the same objective
- For independent batches, use fresh agents rather than fixed worker pools
- Keep agents attached unless they must outlive the process (e.g., servers, watchers)
- Use `detach: true` only for long-lived services

---

## Session Startup

**At the start of every session, read:**
1. `docs/roadmap.md` — project goals and direction
2. The recent entries at the top of `docs/progress.md` — current status, decisions, and next steps

Older entries are in `docs/progress-archive.md`. Search that archive only when a specific historical topic is relevant; **never read the whole archive.**

This ensures you have the most recent context and understand the work in progress.

---

## Questions and Clarification

If requirements are ambiguous or you need guidance:
- Use `ask_user` to gather structured input
- Ask clarifying questions rather than assuming
- Wait for responses before proceeding

If uncertain about approach or blocked after distinct attempts:
- Explain the blocker
- Request guidance
- Return best evidence so far
