# Changelog (`CHANGELOG.md`)

Notable changes in **Mine-Imator: Legacy Reborn**, based on repository history and published GitHub releases.

---

## Unreleased (Local Workspace WIP — Not on `origin/master`)

- Vulkan graphics backend prototype (`RendererBackend`, `VulkanContext`, `ShaderLoadVulkan`, `shaderc`)
- Timeline Animation Layers (`AnimLayers`: additive/override blend modes, weights, mute/solo/lock, merge down)
- ExternalRig & `ufbx` skeletal rig/morph/animation import + 2-bone/FABRIK IK (`ExternalRig`, `ufbx`)
- 3D PBR Voxel/Smooth Displacement (`Displacement`)

---

## `origin/master` (Post-`v1.1.0` Commits)

### `4c5b345d` & `a06f1a17` (PR #4) — Volumetrics, Shader Cache & QoL
- **Volumetric Object Shadows**: 3D Volume objects can now cast shadows from the sun and shadow-enabled lights (`volume_shadow.glsl`, `tl_ext_prepare_volume_shadows`, `tl_ext_submit_volume_shadows`).
- **Volumetric Sky Clouds (W.I.P)**: Added raymarched volumetric sky clouds (`SkyClouds.cpp`, `shader_sky_clouds.*`, `sky_cloud_medium.glsl`) with height mist and fog scatter integration.
- **Workbench & QoL**: Removed HDR Light from the workbench menu, added `Normal` vs `3D Directional` audio toggle in workbench, fixed planar mirror shadow depth clipping (`shader_depth.fsh`), and refined precompiled shader cache handling on Windows.

### `aafcd065` (`v1.1.0` Metadata Bump — Untagged on GitHub Releases)
- **Rendering & Shaders**:
  - Fixed mirror shadows, contact/close-up shadow striping, point/spot sky artifacts, and multi-bounce planar mirror passes.
  - Expanded LabPBR 1.3 / SEUS material & normal map pipeline (normal strength, Parallax Occlusion Mapping, emissive boost, baked AO) and D3D11/OpenGL parity (dropped stale `.d3d` blobs for modified fragment shaders).
- **Materials & Loading**:
  - Added per-timeline, per-material slot overrides for imported `.obj`/`.mtl`, `.gltf`/`.glb`, and `.bbmodel` models (`ExtMatOverride`).
  - Clamped subsurface radius (`0..1`) and stripped malformed PNG `iCCP` chunks (`Sprite.cpp`) to silence `libpng` warnings.
- **3D Spatial Audio & Surround**:
  - Added `SpatialAudio.cpp/.hpp` with world-space range, falloff, camera panning/surround, distance muffling, Doppler shift, fade-in/out, LPF/HPF/radio/megaphone filters, reverb presets, and `5.1 Surround audio` movie export.
- **Assets & Data**:
  - Updated bundled Minecraft assets from `26.3-snapshot-9` to `26.3` (`26.3.midata`, `26.3.zip`).
- **UI & Polish**:
  - Added per-category gizmo visibility toggles, shorter title, `SCA_Y` slider label fix, missing translation keys in `english.milanguage`, renamed `ANIMATION MODIFIERS` to `MODIFIERS`, and organized Render Settings into 6 labeled sections.
- **Versioning & CI**:
  - Bumped app/installer/workflow defaults from `1.0.0` to `1.1.0` and switched `.github/workflows/release.yml` to manual `workflow_dispatch` triggers.

---

## `v1.0.0` (2026-11-23 — Published GitHub Release)

Forked from **Mine-imator 2.0.2 Continuation Build (`1.0.15 Alpha 1`)** (`c9b018d4`).

- **Pre-2.0 Lightweight Render Pipeline**: Restored single-pass pre-2.0 rendering optimized for weaker/older hardware with SSAA, FXAA, CAS sharpening, static shadow map caching, unlimited/capped viewport FPS, background FPS limit, viewport render scale, and auto-save.
- **Lighting & Shadows**: Object light emission (HDR Emissive Light), 3D Volume objects & volumetric lights, contact shadows, cloud & stained-glass shadows, spotlight gobos, hemisphere sky/ground lighting, rim/backlight highlighting, and 24-bit shadow depth packing / transparent shadow fixes (`shader_depth.fsh`).
- **Visual FX & Post-Processing**: Screen Space Reflections (SSR), real-time Planar Mirrors, water ripples & rain puddles, sun lens flare, sun god rays, weather & lens drops, velocity motion blur, radial zoom blur, anime speed lines, cel-shading & edge outlines, Retro PS1/VHS FX, and tone mapping/color grading.
- **Models, Schematics & Video**: External `.obj`/`.gltf`/`.glb`/`.bbmodel` import, `.schem` & `.litematic` schematic support, Video Placer with audio track, FFmpeg 6/7/8 decoding/encoding, WebM (VP9) & Animated GIF export.
- **Animation & Workflow**: Non-destructive Animation Modifiers (Shake, Wave, Spin, Bounce), Scale/Stretch keyframes, 3D onion skinning, 5 work camera bookmarks, color picker eyedropper, composition guides, and Quick Render (`F2`).
- **Packaging & Startup Reliability**:
  - Added Windows x64 Inno Setup installer + portable ZIP (separate AppId/branding, embedded sprites in `BuildResources.cmake`, Windows `--check-startup` & `--prepare-shader-cache` validation).
  - Added Linux x86_64 `.deb`, portable `.tar.gz` (with transitive library + Qt5 plugin bundling via `patchelf` and clean Ubuntu 24.04 verification), and GHCR container package (`ghcr.io/omardotcontent/mine-imator-legacy-reborn:1.0.0`).
