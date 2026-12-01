# GEMINI.md — Antigravity Rules for Mine-Imator: Legacy Reborn

Follow [AGENTS.md](./AGENTS.md) for all rules, architecture conventions, shader parity requirements, and build verification steps in this repository.

Key Antigravity skills available in [`.agents/skills/`](./.agents/skills/):
- `build-and-verify` — local Linux Ninja build and CI Windows/Linux checks
- `shader-parity` — OpenGL / D3D11 / `.d3d` cache rules and `#include` expansion
- `add-timeline-or-render-feature` — adding `TlExtData` properties, `Mappings.cpp` actions, JSON save/load, undo/redo, and `english.milanguage` strings
