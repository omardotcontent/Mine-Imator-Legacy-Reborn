# Mine-Imator: Legacy Reborn (`PROJECT.md`)

## Overview

**Mine-Imator: Legacy Reborn** is an unofficial enhanced build of Mine-imator created and maintained by **OmarDotContent** (`omardotcontent`), forked from [mbandersmc/Mine-imator-2.0.2-Continuation-Build](https://github.com/mbandersmc/Mine-imator-2.0.2-Continuation-Build) (`1.0.15 Alpha 1`, itself based on [stuffbydavid/Mine-imator](https://github.com/stuffbydavid/Mine-imator) `2.0.2`).

Its primary purpose is to bring back and optimize Mine-imator's lightweight, single-pass pre-2.0 (`1.2.9`-style) rendering pipeline for smoother performance on weaker or older hardware, while adding modern visual shaders, PBR/POM material support, 3D model/schematic/video/spatial-audio tooling, and animation/workflow quality-of-life improvements.

> **Project Note (from `README.md`)**: This project is made for fun and personal usage and shared publicly; its features and changes were made with AI assistance.

---

## Versioning, Branding & Distribution

- **External Branding & Release Tags**:
  - **Published GitHub Releases**: `v1.0.0`, `v1.1.0` (Windows x64 + Linux x86_64)
  - **Current Version**: `v1.1.1` (updated app/installer/workflow metadata to `1.1.1`, Minecraft `26.3` assets & full `26.3` World Importer support, FMEA crash/stability fixes)
  - **App Identity**: `APP_DISPLAY_NAME = "Mine-imator: Legacy Reborn"`, `APP_STORAGE_NAME = "Mine-imator-Legacy-Reborn"` (`CppProject/CMakeLists.txt`), Windows AppUserModelID `OmarDotContent.MineImator.LegacyReborn`, Linux package `mine-imator-legacy-reborn` (user data in `~/Mine-imator-Legacy-Reborn/`), allowing side-by-side installation alongside stock Mine-imator.
- **Internal Version Macro Note**:
  - `GmProject/scripts/macros/macros.gml` (and matching generated C++ macros) intentionally retains `mineimator_version = "2.0.2"`, `mineimator_version_sub = "Continuation Build 1.0.15"`, `mineimator_version_extra = "Alpha 1"` alongside `minecraft_version = "26.3"`.
  - About and startup UI (`Scripts42.cpp`, `Scripts77.cpp`) additionally display `"Legacy Reborn Mod • by OmarDotContent"`.

### Supported Platforms

Official CI builds ([`.github/workflows/release.yml`](./.github/workflows/release.yml)) target:
- **Windows (x64)**: Direct3D 11 (`vs_4_0` / `ps_4_0`) with precompiled packaged shader cache (`Data/ShaderCache`), distributed as `Mine-imator-Legacy-Reborn-Windows-x64-Installer.exe` (Inno Setup) and `Mine-imator-Legacy-Reborn-Windows-x64.zip` (portable).
- **Linux (x86_64)**: OpenGL 4.3 Core (with GLSL SSBO batching) + experimental Vulkan backend (`shaderc`), native Wayland & X11 support, distributed as `Mine-imator-Legacy-Reborn-Linux-x86_64.deb` and `Mine-imator-Legacy-Reborn-Linux-x86_64.tar.gz` (self-contained with bundled Qt5 plugins, `libshaderc.so.1`, precompiled Vulkan SPIR-V cache, and `$ORIGIN/lib` via `patchelf`).
- **macOS**: Not supported in release CI (removed in commit `0ae71e3a`).

---

## Feature Inventory (`origin/master` Baseline)

### 1. Lightweight Pre-2.0 Engine & Performance
- **Restored Single-Pass Pipeline**: Removes Mine-imator 2.0's slow Monte Carlo path-tracing / multi-sample accumulation (`shader_high_raytrace`, `shader_high_samples_add`, etc. removed), rendering in a single pass (`render_samples = 1`).
- **Anti-Aliasing & Sharpening**: Supersampling (`SSAA`), configurable `FXAA` edge threshold, and Contrast Adaptive Sharpening (`CAS`).
- **Viewport & Cache Controls**: Static shadow map caching (boosts static viewport FPS), unlimited viewport FPS toggle or custom FPS limit (`15`–`360`), unfocused background FPS limiting, viewport render scale (`25%`–`200%`), compact FPS/stats HUD, auto-save, configurable undo history limit, and Windows D3D11 precompiled shader caching.
- **Shadow Precision & Alpha Fixes**: 24-bit quantized shadow depth packing, empty/transparent pixel discarding (`shader_depth.fsh`), and texture page gutter clearing (`TexturePage.cpp`) to avoid edge bleeding.

### 2. Lighting, Shadows & Atmosphere
- **Material & Normal Maps**: LabPBR 1.3 and SEUS/OldPBR shader formats (auto-detect or manual) with normal strength, Parallax Occlusion Mapping (`POM` height depth & steps), emissive boost, baked AO strength, and foliage light bleeding.
- **Dynamic Object Light Emission (`HDR Emissive Light`)**: Any timeline object can emit real dynamic colored 3D light onto nearby geometry with optional 3D shadows (excluding the emitter itself) and volume scatter boost.
- **Spotlight Gobos / Cookies**: Procedural patterns (window blinds, animated tree canopy, animated water caustics, stained glass window, soft flashlight cookie) or custom image/video textures with scale and rotation controls.
- **Ambient & Rim Lighting**: Hemisphere sky/ground bounce lighting, Fresnel rim/backlight highlighting, Blinn-Phong specular highlights, and night desaturation.
- **Shadows**: Up to `16K` (`Max 16384`) sun shadow buffer, shadow darkness/tint/bias/blur controls, screen-space contact shadows, drifting cloud shadows, and stained-glass colored shadows.
- **Volumetrics & Sky**:
  - **3D Volume Objects**: Volumetric Fog, 3D Cloud Volume, and Volumetric Light Beam shapes with density, edge/noise softness, 3D noise scale, animated wind speed, and volume shadow casting (`volume_medium.glsl`, `volume_shadow.glsl`).
  - **Volumetric Lights & Halos**: Spotlight volumetric cones and point light halos.
  - **Atmosphere**: Atmospheric sun fog scatter and low-lying exponential height mist.
  - **Volumetric Sky Clouds (WIP on `master`)**: Raymarched volumetric sky cloud pass (`SkyClouds.cpp`, `shader_sky_clouds.fsh`, `sky_cloud_medium.glsl`).

### 3. Visual Effects, Reflections & Post-Processing
- **Reflections & Water**: Screen-space reflections (`SSR`, with optional water & puddles-only fast mode), real-time **Planar Mirror** objects (up to 8 simultaneous mirrors and 1–8 recursive bounces, optional reflection blur, and per-mirror toggles for lighting, shadows, SSAO, fog, and sky), animated water ripples, and global rain wetness / concentric raindrop puddles.
- **Camera & Stylized FX**: Global HDR bloom (works in Work Camera), anamorphic lens flare, auto-occluded sun lens flare, sun god rays, velocity motion blur, radial zoom blur, anime speed lines, screen-space falling rain/snow + refractive camera lens raindrops, cel-shading + Sobel ink edge outlines, and Retro PS1 / VHS FX (pixelation, 4x4 Bayer dithering, color quantization, CRT scanlines/curvature, VHS jitter/bleed).
- **Color Grading & Tone Mapping**: Classic (None), Reinhard, ACES Filmic, and AgX tone mappers, plus exposure, gamma, contrast, saturation, vibrance, white balance/tint, shadows/midtones/highlights lift, global chromatic aberration, film grain, and vignette.
- **Categorized Render Settings UI**: Organized into 6 sections (`QUALITY & MATERIALS`, `LIGHTING & SHADOWS`, `ATMOSPHERE & WATER`, `CAMERA & COLOR GRADING`, `STYLIZED & FX`, `MODELS & WORLD`).

### 4. Models, Worlds, Video & Audio
- **External 3D Models**: Import Wavefront `.obj` (+ `.mtl`), glTF 2.0 (`.gltf` / `.glb`), and Blockbench (`.bbmodel`) models (`MeshFiles.cpp`, `Scripts78.cpp`), with per-timeline, per-material slot overrides (emissive, tint, opacity, diffuse image, normal map + DX/GL green-channel flip, PBR material map, roughness/metallic overrides, transparency mode, backfaces, cast shadows).
- **Schematics & Minecraft Data**: Import `.schematic`, Sponge v1/v2/v3 `.schem` (VarInt `BlockData`), and multi-region `.litematic` schematics (`Builder.cpp`, `Scripts55.cpp`, `Scripts78.cpp`), bundled with **Minecraft `26.3`** assets (`GmProject/datafiles/Data/Minecraft/26.3.midata` and `26.3.zip`).
- **Video Placer, Textures & Export**: Video/GIF files as textures (`Sprite.cpp` FFmpeg decoder), **Video Placer** workbench item with optional auto-synced audio track, upgraded FFmpeg 6/7/8 decoding/encoding (`MovieLib.cpp`), and **WebM (VP9)** + **Animated GIF** movie export alongside MP4, MOV, WMV, and PNG sequences (plus cinematic 21:9 aspect templates).
- **3D Positional / Spatial Audio**: World-space audio tracks (`SpatialAudio.cpp`) with hearing range, inner full-volume falloff, camera-relative stereo/surround panning, distance muffling, Doppler shift, fade-in/out, low-pass filter, high-pass/radio/megaphone EQ, room/hall/cave/arena reverb presets, and **5.1 Surround** movie export.

### 5. Animation & Workflow Tools
- **Animation Modifiers**: Non-destructive procedural `Shake / Wiggle`, `Sine Wave / Hover`, `Continuous Spin`, and `Pulse / Bounce` (with squash & stretch) layered on top of keyframes (`Scripts78.cpp`).
- **Timeline & Viewport QoL**: `Scale / Stretch keyframes`, 3D onion skinning, 5 Work Camera bookmarks, color picker screen eyedropper, viewport composition guides (rule of thirds, golden ratio, crosshair, safe areas), Quick Render PNG screenshot (`F2`), and per-category gizmo visibility toggles (lights, camera, environment, particles, audio, folders, bones/IK, planar mirrors, 3D volumes, HDR lights, modifiers).

---

## Project Compatibility & Limitations

- **Project Format (`e_project.FORMAT_CTB_106`, ID `35`)**:
  - Uses Continuation Build's project format number plus Legacy Reborn JSON fields (`ext_props`, `ext_keyframes`, and extra `render_*` settings in `.miproject`).
  - **Vanilla Mine-imator 2.0.2** (`FORMAT_200_PRE_5`, ID `34`) rejects projects with `format > 34`.
  - **Other Continuation/community mods** ignore or drop Legacy Reborn's custom objects, external meshes, shaders, modifiers, and spatial audio extensions. Always back up projects before cross-loading.
- **Rendering Differences**: Projects authored for 2.0's path-traced indirect lighting / raytraced reflections will look different under Legacy Reborn's fast single-pass pipeline and should be tuned using SSR, planar mirrors, hemisphere lighting, and shadow controls.
- **Repository License Status**: Currently there is **no `LICENSE` file** in the repository root (`Installer/Windows/license.txt` still contains upstream stock Mine-imator text noting the upstream source MIT status and non-redistribution binary notice).
- **Support / Issues**: GitHub Issues are currently disabled on `omardotcontent/Mine-Imator-Legacy-Reborn`.

---

## Upcoming / Local WIP (Not Yet on `origin/master`)

Active uncommitted work in the local workspace (see [ROADMAP.md](./ROADMAP.md) for details):
1. **Vulkan Graphics Backend + `shaderc`** (`RendererBackend`, `VulkanContext`, `ShaderLoadVulkan`)
2. **Animation Layers** (`AnimLayers`: additive/override layers, weights, mute/solo/lock)
3. **ExternalRig via `ufbx`** (`ExternalRig` + `ufbx.c/.h`: FBX/glTF skinned skeletons, IK, morph targets, animation clip import)
4. **3D PBR Displacement** (`Displacement`: voxel & smooth 3D mesh displacement + POM controls)
