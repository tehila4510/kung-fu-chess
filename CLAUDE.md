# CLAUDE.md

Kung Fu Chess: C++17 real-time chess, built as a design bootcamp project ("cracking the design").

The full project instructions are shared with Cursor. Do not duplicate them here:

@AGENTS.md

## Where things stand

See @PROJECT_STATUS.md. Update it when a roadmap step changes state.

## Sources of truth

| Topic | File |
|-------|------|
| Conventions, layout, build | `AGENTS.md` (keep in sync with `.cursor/rules/agents.mdc`) |
| Current architecture and locked-in decisions | `.cursor/rules/architecture.mdc` |
| High-scale target design (Hebrew) | `Server_Design.md` |
| Per-step implementation plans | `.cursor/plans/` |

`.github/copilot-instructions.md` is outdated (it describes `Board.h` / `Game.h`). Do not rely on it.
`.cursor/rules/english-thinking.mdc` is Cursor-specific.

## Working with the user

- The user writes in Hebrew: answer in Hebrew. Code, comments and identifiers stay in English.
- Until now the workflow was step by step: Claude wrote prompts and Cursor implemented them. Ask which mode the user wants before large code changes.
- Do not commit or push unless asked.

## Verify

```powershell
.\build.bat test
.\build.bat server-test
```
