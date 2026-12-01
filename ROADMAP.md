# Roadmap & Active WIP (`ROADMAP.md`)

Tracks the current state of **Mine-Imator: Legacy Reborn** across the published release, `origin/master`, and active local work-in-progress.

---

## 1. Current Baseline (`origin/master`)

- **Published Release**: `v1.0.0` (Windows x64 installer/portable ZIP, Linux x86_64 `.deb`/`.tar.gz`, GHCR Docker image)
- **Committed on `origin/master` (ahead of `v1.0.0` tag)**:
  - `v1.1.0` rendering, PBR/POM, 3D spatial audio + 5.1 surround export, per-object OBJ/MTL material overrides, Minecraft `26.3` assets, and categorized Render Settings UI (`aafcd065`)
  - Volumetric object shadow casting, precompiled Windows shader cache pipeline, HDR Light removal from workbench, 3D/Standard audio option in workbench, QoL & bug fixes (`a06f1a17`, `4c5b345d`)
- **In-Progress on `origin/master`**:
  - **Volumetric Sky Clouds (`W.I.P`)**: Raymarched volumetric clouds with sun scattering, distance fog, and height mist (`Render/SkyClouds.*`, `shader_sky_clouds.*`, `sky_cloud_medium.glsl`). Needs visual polish, performance tuning, and release tagging alongside `v1.1.0`.

---

## 2. Active Uncommitted Local WIP Initiatives

These four major subsystems are actively being developed in the local workspace (`Mine-imator/`), and are **not yet committed to `origin/master`**:

### A. Vulkan Graphics Backend + `shaderc`
- **Files**: `CppProject/Render/RendererBackend.hpp/.cpp`, `CppProject/Render/VulkanContext.hpp/.cpp`, `CppProject/Asset/ShaderLoadVulkan.cpp`, `CppProject/External/shaderc/`, `CppProject/External/Linux/libshaderc.so.1`
- **Scope**:
  - Runtime selectable graphics backend (`e_gfx_OPENGL`, `e_gfx_DIRECTX11`, `e_gfx_VULKAN`) with startup hardware probing and preference persistence (`action_setting_graphics_backend`).
  - Runtime GLSL-to-SPIR-V shader compilation via dynamically loaded `libshaderc` (`ShaderLoadVulkan.cpp`) with hash-based caching and `VulkanSwapchain` presentation.
- **Remaining Work**: Full render-pass parity with OpenGL/D3D11, cross-platform Windows/Linux CI packaging for `shaderc` & Vulkan runtime, and stability testing.

### B. Animation Layers
- **Files**: `CppProject/Asset/AnimLayers.hpp/.cpp`
- **Scope**:
  - Multi-layer timeline stack (`Base` layer + user layers) with `Override` and `Additive` blend modes (`AnimLayerBlendMode`), per-layer weight (`0.0`–`1.0`), mute, solo, lock, duplicate, reorder, and merge down.
  - Integrated timeline header controls, layer panel UI, `.miproject` JSON serialization (`anim_layers_save_project_json` / `anim_layers_save_tl_json`), and native undo/redo sync (`action_anim_layers_history`).
- **Remaining Work**: Edge-case testing across all timeline types, keyframe editing polish, and merge/bake validation.

### C. ExternalRig (Skinned Rigs, Morph Targets & `ufbx` Support)
- **Files**: `CppProject/Asset/ExternalRig.hpp/.cpp`, `CppProject/External/ufbx.c/.h`
- **Scope**:
  - Full skeletal hierarchy, inverse bind matrices, skinning, rigid per-bone submeshes, morph target deltas/weights, and embedded animation track import (`Translation`, `Rotation` Euler/Quaternion, `Scale`, `Weights`; `LINEAR`, `STEP`, `CUBICSPLINE`) across glTF/GLB, Blockbench `.bbmodel`, and FBX (`ufbx`).
  - Timeline part spawning/syncing, X-ray bone overlays (Octahedron, Stick, Spheres) with click-through picking, pose reset/mirror QoL actions, and custom Inverse Kinematics (2-bone analytic + N-bone FABRIK).
- **Remaining Work**: FBX/glTF/Blockbench rig edge cases, `.miproject` persistence verification, and UI polish.

### D. 3D PBR Displacement
- **Files**: `CppProject/Render/Displacement.hpp/.cpp`
- **Scope**:
  - Runtime 3D mesh displacement (`Off`, `3D Voxel`, `3D Smooth`, `POM (Shader)`) driven by normal/height maps on blocks, ground, water, and timeline objects.
  - Per-frame triangle (`kMaxTotalCachedTriangles` / `g_project_render_pbr_disp_max_tris`) and closest-object (`g_project_render_pbr_disp_max_objects`) budgets, per-object face-mask overrides, and cached displaced `VertexBuffer` management.
- **Remaining Work**: Performance profiling on large sceneries, seamless UV/normal boundary handling, and combined shader/POM integration testing.

---

## 3. Repository & Packaging Roadmap

- **Tag & Publish Next Release**: Once `origin/master` volumetric clouds and current fixes stabilize (or WIP branches land), trigger `.github/workflows/release.yml` for the next tagged release.
- **Repository Licensing**: Decide and add an explicit root `LICENSE` file (currently unconfigured) and update `Installer/Windows/license.txt` accordingly.
- **Internal Version Macros**: Decide whether `GmProject/scripts/macros/macros.gml` should remain on `"2.0.2 Continuation Build 1.0.15 (Alpha 1)"` or move to explicit Legacy Reborn version identifiers.
- **Support Channel**: GitHub Issues are currently disabled on `omardotcontent/Mine-Imator-Legacy-Reborn`; document or enable an official bug-report/support channel when ready.
