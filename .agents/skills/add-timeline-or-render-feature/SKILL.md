---
name: add-timeline-or-render-feature
description: >-
  Implement a new Mine-Imator: Legacy Reborn timeline property, render setting,
  workbench object, or UI control following the C++-first workflow (Scripts78.cpp,
  TlExtData, Mappings.cpp, JSON save/load, undo/redo, and english.milanguage).
---

# Add Timeline or Render Feature

Legacy Reborn extends Mine-imator primarily in C++ rather than regenerating `CppProject/Generated/` from `GmProject/` via `CppGen`. Follow this checklist to keep UI, save files, undo/redo, and builds consistent.

## 1. Choose the Right Storage Location

- **Timeline / Keyframe per-object property**:
  - Add fields with safe defaults to `struct TlExtData` in `CppProject/Generated/Scripts78.cpp`.
  - Update `TlExtHasNonDefault(...)` so default-valued timelines do not bloat `.miproject` JSON.
  - Serialize/deserialize in `WriteExtDataFields(...)` and `ReadExtDataFields(...)` used by `tl_ext_save_json` / `tl_ext_load_json` (`ext_props` and `ext_keyframes` inside `.miproject`).
  - Handle copying/cloning in `tl_ext_copy` / `tl_ext_copy_keyframe`, and keyframe insertion in `tl_ext_on_keyframe_add`.
- **Global project render setting**:
  - Add variable storage (in `Globals.cpp` or `Scripts78.cpp`), initialize defaults in `project_reset_render` (`Scripts46.cpp`/`Scripts44.cpp`), and save/load with fallback defaults in `project_save_render` (`Scripts47.cpp`) and `project_load_render` (`Scripts46.cpp`).
  - Include in `history_copy_render_settings` (`Scripts41.cpp` / `Scripts78.cpp`) so render preset/reset undo works.

## 2. Wire Actions & IDs (`Mappings.cpp` + `Scripts.hpp`)

- **Do NOT re-run `CppGen`**: register custom action callbacks manually in `CppProject/Generated/Mappings.cpp` using unused `IntType(29xx)` / `IntType(30xx)` IDs (check the highest existing custom ID in `Mappings.cpp` first to avoid collisions!).
- Declare `extern` functions in `CppProject/Generated/Scripts78.cpp` or `Scripts.hpp` / calling `Scripts*.cpp` files (remember Windows MSVC linkage requires `extern` declarations inside `namespace CppProject`).
- Check `GetExtTbx(...)` / `GetRenderSettingTbx(...)` in `Scripts78.cpp` if the control needs a dedicated `obj_textbox` for numeric dragger/meter input.

## 3. Undo / Redo Integration

- **Timeline/Keyframe edits**: Route edits through `action_tl_ext_history` (`IntType(2948)`) / the snapshot helper in `Scripts78.cpp`, passing a unique `actionTag` when continuous slider dragging should coalesce into one undo step.
- **Global render/app edits**: Use `history_set_var(...)` or `history_set(...)` and check `!(sReal(history_undo) > 0) && !(sReal(history_redo) > 0)` before recording history.
- Always invalidate `global::render_samples = -IntType(1);` (and `render_invalidate_shadow_cache();` if shadows are affected).

## 4. Localization (`english.milanguage`)

- Never hardcode visible labels, tooltips, or menu titles in C++.
- Add every UI string key (and optional `*tip` key) to `GmProject/datafiles/Data/Languages/english.milanguage`.
- Keep JSON syntax valid in `english.milanguage` (trailing commas break JSON loading!).

## 5. Build & Verify

- Use the `build-and-verify` skill (`cmake --build build -j$(nproc)`).
- If adding shaders/uniforms, also apply the `shader-parity` skill.
- Sync `build/Data/Languages/english.milanguage` if testing the local binary directly from `build/`.
