# AGENTS.md — Mine-Imator: Legacy Reborn

Guidance for AI coding agents (Antigravity, Codex, Claude Code, Copilot) working in this repository.

## Project Context

- **Product**: **Mine-Imator: Legacy Reborn** (maintained by **OmarDotContent**), an unofficial C++17 / Qt 5.15 fork built on **Mine-imator 2.0.2 Continuation Build (1.0.15 Alpha 1)** with **Minecraft 26.3** assets (`origin/master`).
- **Core Goal**: Restore and optimize the lightweight single-pass pre-2.0 (`1.2.9`-style) render pipeline for older/weaker hardware while integrating modern shaders, PBR/POM, post-FX, 3D model/video/spatial-audio support, and animation/workflow tools.
- **Read first**:
  - [PROJECT.md](./PROJECT.md) — overview, versioning, feature matrix, and `.miproject` compatibility
  - [ARCHITECTURE.md](./ARCHITECTURE.md) — subsystem map, render pipeline, shader loading, and `Scripts78.cpp` extension layer
  - [ROADMAP.md](./ROADMAP.md) — separation between `origin/master` baseline and uncommitted local WIP
  - [CppProject/BUILD.md](./CppProject/BUILD.md) and [.github/workflows/release.yml](./.github/workflows/release.yml) — build & CI packaging reference
- **Antigravity Skills** (read before executing those workflows):
  - [build-and-verify](./.agents/skills/build-and-verify/SKILL.md)
  - [shader-parity](./.agents/skills/shader-parity/SKILL.md)
  - [add-timeline-or-render-feature](./.agents/skills/add-timeline-or-render-feature/SKILL.md)

---

## Baseline vs. Uncommitted Local WIP Warning

Check `git status` before assuming whether a feature is published or in-progress:
- **`origin/master` (`v1.1.1`)** includes the Vulkan graphics backend + `shaderc`, native Linux Wayland support, `AnimLayers`, `ExternalRig` / `ufbx`, `Displacement`, Tier 1 PBR/GI/AtmoSky lighting, and the `v1.1.1` World Importer `26.3` & FMEA hardening fixes.
- **Never discard, revert, or overwrite uncommitted local WIP** unless the user explicitly asks. Keep docs and changes clear about what is on `origin/master` vs. local WIP.

---

## Mandatory Development Workflow (C++-First)

1. **Edit `CppProject/` directly — do NOT blindly re-run `CppGen`**:
   - Although upstream Mine-imator transpiles `GmProject/` GML into `CppProject/Generated/` via `CppGen`, **Legacy Reborn's native C++ sources in `CppProject/Generated/` contain extensive hand-edited fork features** (`Scripts78.cpp`, `Scripts49.cpp`, `Scripts50.cpp`, `Scripts57.cpp`, `Scripts61.cpp`, `Mappings.cpp`, `Globals.cpp`, `Scripts.hpp`).
   - As noted in `CppProject/Asset/BuildResources.cmake`, re-running `CppGen` indiscriminately can overwrite hand-edited fork features.
   - Put new self-contained fork logic in dedicated C++ files (e.g. `CppProject/Asset/`, `CppProject/Render/`, or `CppProject/Generated/Scripts78.cpp`) and wire minimal hooks in `Generated/` files.
2. **Keep `GmProject/datafiles/` synced**:
   - **No hardcoded UI strings**: add all user-facing labels, tooltips, menu items, and section headings to `GmProject/datafiles/Data/Languages/english.milanguage` and look them up via `text_get(...)` / `text_exists(...)`.
   - Keep `GmProject/datafiles/Data/` and `GmProject/datafiles/Particles/` accurate — both local builds and CI copy them directly.
   - If you register or modify sprite frames in `Mappings.cpp` / `GmProject/sprites/`, keep the frame count in `Mappings.cpp`'s `AddSprite(...)` exact with the `.yy` file, because `CppProject/Asset/BuildResources.cmake` validates frame counts at CMake configure time.
3. **Respect version & branding macros**:
   - External branding/installers/workflows use **Mine-Imator: Legacy Reborn** (`1.1.1` in `Installer/Windows/setup.iss`, `Installer/Linux/Mine-imator/DEBIAN/control`, `Installer/Linux/Mine-imator/usr/share/applications/mine-imator-legacy-reborn.desktop`, `CppProject/Asset/Icons/appicon.rc`, `GmProject/options/linux/options_linux.yy`, `CppProject/Generated/Mappings.cpp`, `.github/workflows/release.yml`, and `CMakeLists.txt` `APP_DISPLAY_NAME` / `APP_STORAGE_NAME`).
   - `GmProject/scripts/macros/macros.gml` (and matching generated C++ macros) intentionally keeps `"2.0.2 Continuation Build 1.0.15 (Alpha 1)"` internally alongside `minecraft_version` `"26.3"`. Do not change internal version or `project_format` macros unless explicitly requested.

---

## Non-Negotiable Code & Compatibility Rules

1. **D3D11 (Windows) + OpenGL (Linux) Shader Parity**:
   - Shaders live in `CppProject/Asset/Shaders/` as GLES-style `.vsh`/`.fsh` (plus `.glsl` includes expanded by `Shader::Load()`).
   - `ShaderLoadOpenGL.cpp` converts them to GLSL (`#version 430` with SSBOs on Linux); `ShaderLoadD3D11.cpp` converts them to HLSL (`vs_4_0` / `ps_4_0`).
   - **Critical D3D11 gotcha**: `ShaderLoadD3D11.cpp` embeds precompiled pairs from `CppProject/Asset/Shaders/Compiled/<name>.{vsh,fsh}.d3d`. If **both** `.vsh.d3d` and `.fsh.d3d` exist for a shader (`haveEmbeddedPair`), D3D11 loads the stale `.d3d` bytecode instead of recompiling your edited `.vsh`/`.fsh`! Whenever you edit a `.vsh` or `.fsh` that still has a `.d3d` pair in `Compiled/`, remove its stale `.d3d` blob (or regenerate it) so Windows uses the updated shader.
   - Keep uniform types (`// static` vs per-object batched), HLSL/GLSL intrinsic compatibility, and sampler indices aligned across OpenGL, D3D11 (and Vulkan when touching the WIP backend).
2. **Preserve `.miproject` Compatibility & Undo/Redo**:
   - `project_format` is `e_project_FORMAT_CTB_106` (`35`). Save new timeline/keyframe data inside `ext_props` / `ext_keyframes` via `tl_ext_save_json` / `tl_ext_load_json` (and project-level render keys with safe defaults in `project_load_project` / `project_save_project`) so existing projects continue loading cleanly.
   - Always route user-editable state changes through Mine-imator's undo/redo history (`history_set` / `history_set_var` or `action_tl_ext_history` `IntType(2948)` in `Scripts78.cpp`) so Ctrl+Z / Ctrl+Y never corrupt timeline or keyframe pointers.
   - Clamp inputs safely (e.g., `std::clamp`, valid ID checks with `instance_exists(...)` / `ds_list_valid(...)` / `surface_exists(...)`).
3. **Protect Release Configuration & CI Packaging**:
   - **Keep `dev_mode` `false`** in `GmProject/scripts/macros/macros.gml` and generated code (`DEBUG_MODE` vs `RELEASE_MODE` in `CMakeLists.txt`). Do not leave temporary debug flags enabled.
   - Do not break Windows `--prepare-shader-cache` / `--check-startup` in `AppHandler.cpp` & `ShaderLoadD3D11.cpp`, or Linux `$ORIGIN/lib` / `qt.conf` / `patchelf` bundling in `.github/workflows/release.yml`.
   - Maintain single-pass pre-2.0 performance discipline: avoid unconditionally running expensive passes (G-buffer, SSR, mirror bounces, volumetric raymarching) when disabled, and invalidate `render_invalidate_shadow_cache()` when scene/shadow-affecting state changes.
   - Supported release targets are **Windows (x64)** and **Linux (x86_64)** (no macOS CI runner/release support).
4. **Repository Licensing Note**:
   - This repository currently has **no root `LICENSE` file**. Do not invent or assume a license header in new files unless requested.

---

## Mandatory Verification Before Finishing

1. **Local Linux Build Check** (required after any C++ / CMake / resource / shader change):
   ```bash
   cmake --build build -j$(nproc)
   ```
   (From `Mine-imator/`. If CMake files, `.qrc` assets, or `Mappings.cpp` sprites changed, verify CMake reconfigure succeeds cleanly too.)
2. **Runtime Data Sync Check** (if testing the local binary):
   - Ensure `build/Data/` and `build/Particles/` reflect any edits to `GmProject/datafiles/Data/` or `GmProject/datafiles/Particles/`.
3. **Cross-API & Localization Audit**:
   - Inspect any modified shaders for GLSL + HLSL compatibility (`ShaderLoadD3D11.cpp` rules) and verify no stale `.d3d` pairs remain in `CppProject/Asset/Shaders/Compiled/`.
   - Confirm all new UI keys exist in `GmProject/datafiles/Data/Languages/english.milanguage`.
   - Report honestly what was built/verified on Linux vs. what was only statically checked (e.g., Windows D3D11 builds).
