# Contributing to Mine-Imator: Legacy Reborn (`CONTRIBUTING.md`)

Thank you for checking out **Mine-Imator: Legacy Reborn**! Please read [PROJECT.md](./PROJECT.md), [ARCHITECTURE.md](./ARCHITECTURE.md), and [AGENTS.md](./AGENTS.md) before making changes.

---

## Key Workflow Rules

1. **C++-First Development**:
   - Edit C++ sources in `CppProject/` directly (especially `CppProject/Generated/Scripts78.cpp` for self-contained extensions, `CppProject/Asset/`, and `CppProject/Render/`).
   - **Do not blindly re-run `CppGen`**: `CppProject/Generated/` contains extensive hand-edited fork features that `CppGen` does not know about and would overwrite.
2. **Keep `GmProject/datafiles/` & Sprites Synced**:
   - Place every new UI label, menu option, and tooltip in `GmProject/datafiles/Data/Languages/english.milanguage` (valid JSON, no hardcoded UI strings).
   - If modifying sprites in `GmProject/sprites/`, ensure the frame count in `CppProject/Generated/Mappings.cpp` (`AddSprite(...)`) matches the sprite's `.yy` file (`CppProject/Asset/BuildResources.cmake` enforces this at configure time).
3. **Shader Parity (OpenGL + Direct3D 11)**:
   - Shaders in `CppProject/Asset/Shaders/` must work in both `ShaderLoadOpenGL.cpp` (GLSL 4.30) and `ShaderLoadD3D11.cpp` (HLSL `vs_4_0` / `ps_4_0`).
   - Avoid HLSL-reserved identifiers (`sample`, `point`, `line`, `matrix`, `linear`, `texture`, etc.), keep `for` loops in canonical `for (int i = 0; i < N; i++)` form, and always use 2-arg `atan(y, x)`.
   - **Stale `.d3d` trap**: If you modify `<shader>.vsh` or `<shader>.fsh` (or an included `.glsl` file) and both `<shader>.vsh.d3d` and `<shader>.fsh.d3d` exist in `CppProject/Asset/Shaders/Compiled/`, remove the stale `.d3d` blob so Windows D3D11 recompiles instead of loading outdated bytecode.
4. **Compatibility & Undo/Redo**:
   - Save per-timeline/keyframe extensions in `ext_props` / `ext_keyframes` (`tl_ext_save_json` / `tl_ext_load_json`) so existing `FORMAT_CTB_106` projects remain loadable.
   - Wrap interactive property edits in `history_set` / `history_set_var` or `action_tl_ext_history` (`IntType(2948)`) for clean Ctrl+Z / Ctrl+Y support.
   - Keep `dev_mode` set to `false` in `GmProject/scripts/macros/macros.gml` and generated code.

---

## Building & Testing Locally

See [CppProject/BUILD.md](./CppProject/BUILD.md) for Linux and Windows build commands. At minimum before opening a PR:
1. Verify a clean CMake/Ninja build passes (`cmake --build build -j$(nproc)` on Linux).
2. Confirm no unintended files, `dev_mode = true`, or debug logs are committed.
3. Explicitly note in your PR description which platform(s) you built and tested (Linux OpenGL vs. Windows D3D11).

---

## Pull Requests & Support

- GitHub Issues are currently disabled on `omardotcontent/Mine-Imator-Legacy-Reborn`.
- Check `git status` and [ROADMAP.md](./ROADMAP.md) if working from a local clone so unrelated WIP changes are not mixed into PRs.
- Note that the repository does not currently include a root `LICENSE` file.
