# Architecture Guide (`ARCHITECTURE.md`)

Technical reference for **Mine-Imator: Legacy Reborn** (`origin/master` baseline, plus a clearly marked preview of local uncommitted WIP).

---

## 1. Repository Layout

| Path | Role |
| :--- | :--- |
| `CppProject/` | Native C++17 / Qt 5.15 application source, CMake build (`CMakeLists.txt`), shaders, and generated scripts |
| `CppProject/Generated/` | Transpiled & **hand-extended** C++ sources (`Scripts1..78.cpp`, `Scripts.hpp`, `Globals.cpp`, `Mappings.cpp`, `GmlFunc.hpp`) |
| `CppProject/Asset/` | Resource types: `Shader*`, `MeshFiles*`, `SpatialAudio*`, `Sprite*`, `Surface*`, `VertexBuffer*`, `BuildResources.cmake` |
| `CppProject/Render/` | `GraphicsApiHandler`, `FrameBuffer`, `Texture`, `TexturePage`, `PrimitiveRenderer`, `VertexBufferRenderer`, `SkyClouds` |
| `CppProject/Library/` | Native FFmpeg (`MovieLib.cpp`), file/dialog (`FileLib.cpp`), and Windows/platform helpers |
| `CppProject/World/` | Block/chunk/schematic mesh builder (`Builder.cpp`, `World.hpp`, `Section`, `Block`, `Chunk`) |
| `CppProject/Gml/` | GML runtime bindings (`AudioFunc.cpp`, `WindowFunc.cpp`, `FileFunc.cpp`, `RenderFunc.cpp`, etc.) |
| `CppProject/External/` | Bundled headers/libs (`simplexnoise1234`, `zlib.h`/`zconf.h`/`zipconf.h`, `avconfig.h`, platform static libs) |
| `GmProject/` | GameMaker project sources, **authoritative `datafiles/`** (`Data/Languages/english.milanguage`, `Data/Minecraft/26.3*`, `Data/Render/`, `Particles/`), and `sprites/` embedded via `BuildResources.cmake` |
| `CppGen/` | Upstream C# GML-to-C++ transpiler (maintained, **not** safe to blindly run over hand-edited `CppProject/Generated/`) |
| `Installer/` | Windows Inno Setup (`Installer/Windows/setup.iss`) and Debian package metadata (`Installer/Linux/Mine-imator/`) |
| `.github/workflows/release.yml` | Manual `workflow_dispatch` CI build & release pipeline for Linux (`x86_64`), Windows (`x64`), and GHCR |

---

## 2. C++-First Model (`CppProject/Generated/` vs `GmProject/`)

Upstream Mine-imator compiles `GmProject/` GML to `CppProject/Generated/` using `CppGen`. In **Legacy Reborn**, the repo moved to a **C++-first workflow**:
- `CppProject/Generated/Scripts78.cpp` holds the core Legacy Reborn C++ extensions (importers, `TlExtData`, mirror passes, volumetric helpers, Frame Editor custom panels, 3D gizmos, undo/redo snapshots).
- Core generated files (`Scripts3.cpp`, `Scripts20.cpp`, `Scripts21.cpp`, `Scripts31.cpp`, `Scripts34.cpp`, `Scripts46..58.cpp`, `Scripts60..76.cpp`, `Mappings.cpp`, `Globals.cpp`, `Scripts.hpp`) contain direct C++ hooks calling into `Scripts78.cpp` or `Asset/`/`Render/`.
- `CppProject/Asset/BuildResources.cmake` generates `index.qrc` directly from:
  1. `CppProject/Asset/**/*.{png,vsh,fsh,glsl,d3d}` (excluding `Asset/Sprites/`).
  2. `GmProject/sprites/<name>/*.png` matched against `AddSprite("...", ..., <count>,` calls in `CppProject/Generated/Mappings.cpp` and frame entries in `<name>.yy`.

---

## 3. Rendering Pipeline (`Scripts49.cpp`, `Scripts50.cpp`, `Scripts51.cpp`, `Scripts78.cpp`)

Legacy Reborn replaces Mine-imator 2.0's path-traced/multi-sample accumulation pipeline with a **single-pass pre-2.0 forward + post-processing pipeline** (`render_high` in `Scripts49.cpp`, setting `global::render_samples = 1`):

```text
1. render_planar_mirrors(highQuality)    [Scripts78.cpp: up to 8 mirrors, 1..8 bounces]
2. render_high_gbuffer()                 [if SSAO, SSR, contact shadows, outline, volumetric lights, motion FX, or DOF]
3. render_high_ssao()                    [SSAO + separable/joint blur]
4. render_high_shadows()                 [Sun, Point, Spot shadow maps; optional static shadow map cache]
5. render_high_fog()                     [Fog pass if background fog or height mist active]
6. render_high_scene(ssao, shadows)      [Sun/Point/Spot/Night/HDR-emissive lights + material/POM + SSR]
7. render_high_scene_post(...)           [Fog apply, volumetric lights/objects, lens flare, god rays, contact shadows, outline]
8. RenderSkyClouds(...)                  [Optional volumetric sky clouds pass when combined pass]
9. render_post(...)                      [Glow, global HDR bloom, DOF, motion/radial/speed lines, weather/lens drops, Retro FX, CA, FXAA, CAS, tone mapping/grading]
10. Blit/downsample (SSAA + viewport scale) -> render_target
```

### Key Rendering Subsystems
- **Planar Mirrors (`Scripts78.cpp`)**: Collects up to 8 closest active mirror timelines per frame, computes mirrored camera & oblique clip plane (`uMirrorClipPlane`), supports up to `kMaxMirrorBounces = 8`, optional 2-pass Gaussian blur, and per-mirror flags (`mirror_lighting`, `mirror_shadows`, `mirror_ssao`, `mirror_fog`, `mirror_sky`).
- **3D Volume Objects & Shadows (`Scripts78.cpp`, `volume_medium.glsl`, `volume_shadow.glsl`)**: Raymarched Fog, 3D Cloud Volume, and Light Beam primitives using packed transform/parameter arrays (`tl_ext_submit_volume_xforms`, `tl_ext_prepare_volume_shadows`, `tl_ext_submit_volume_shadows`).
- **HDR Emissive Lights (`Scripts78.cpp`)**: Collects sample points across characters/bodyparts/blocks/scenery/items/models (`CollectHdrLightSamplePoints`) and submits dynamic light and optional shadow passes while excluding the emitter (`g_hdr_shadow_exclude_tl`).
- **Volumetric Sky Clouds (`Render/SkyClouds.cpp`, `shader_sky_clouds.*`, `sky_cloud_medium.glsl`)**: Renders raymarched sky clouds with sun silver-lining and height/distance fog integration (currently marked WIP on `master`).

---

## 4. Cross-API Shader Pipeline (`Shader.cpp`, `ShaderLoadOpenGL.cpp`, `ShaderLoadD3D11.cpp`)

Shaders in `CppProject/Asset/Shaders/` are written in GLES 1.0 syntax and loaded by `Shader::Load()`:

1. **Fragment Includes**: `Shader::Load()` expands `#include "<name>.glsl"` directives before parsing uniforms so both API loaders see identical uniforms.
2. **Uniform Classification**:
   - `// static` uniforms -> per-pass constant buffer (`StaticBuffer` `b0` on D3D11; standard GL uniforms on OpenGL).
   - Non-static uniforms (when `VERTEX_BUFFER` batching is enabled) -> per-object batched buffer (`ObjectBuffer` `b1` capped at `MAX_BATCH_BUFFER_SIZE = 64 KB` on D3D11; SSBO `binding = 2` capped at `100 KB` on OpenGL 4.3).
3. **OpenGL Loader (`ShaderLoadOpenGL.cpp`)**:
   - Probes GLSL `400` (`textureQueryLod`) and `430` (SSBO batching) in `Shader::Init()`.
   - Rewrites `texture2D` calls into `_sampleUvRect(...)` with gutter-clamped atlas UVs.
4. **Direct3D 11 Loader (`ShaderLoadD3D11.cpp`)**:
   - Regex-translates GLES types/intrinsics (`vec*` -> `float*`, `mix` -> `lerp`, `fract` -> `frac`, `atan` -> `atan2`, `M * v;` -> `mul(M, v)`, `for` -> `[loop] while`) into HLSL `vs_4_0` / `ps_4_0`.
   - **Cache lookup precedence**:
     1. Packaged cache (`<app>/Data/ShaderCache/<sha256>.cso`)
     2. Writable user cache (`<CacheLocation>/Direct3D11/<sha256>.cso`)
     3. Embedded precompiled pair (`:/Shaders/Compiled/<name>.{vsh,fsh}.d3d`) — **only used if BOTH `.vsh.d3d` and `.fsh.d3d` exist (`haveEmbeddedPair`)**
     4. Runtime `D3DCompile(...)` fallback
   - On Windows CI, `Mine-imator-Legacy-Reborn.exe --prepare-shader-cache` precompiles `.cso` files into `Data/ShaderCache`, and `--check-startup` verifies zero runtime shader compilation is needed on launch.

---

## 5. Extension State, Serialization, Actions & Undo/Redo (`Scripts78.cpp`)

- **State Maps**: Per-timeline defaults live in `g_tlExtDefault`, per-keyframe overrides in `g_kfExtMap`, and evaluated runtime values in `g_tlExtMap` using `struct TlExtData`.
- **Serialization (`tl_ext_save_json`, `tl_ext_load_json`)**:
  - Hooks inside `Scripts48.cpp` (`project_save`) and `Scripts46.cpp` (`project_load`) write/read `ext_props` (timeline-level) and `ext_keyframes` (keyed by frame position) inside `.miproject` JSON, preserving `project_format = e_project_FORMAT_CTB_106` (`35`).
  - Global render settings are written/read in `Scripts47.cpp` / `Scripts46.cpp` with safe defaults.
- **Custom Action Dispatch (`Mappings.cpp`)**:
  - Custom action IDs (`2903+`, `2948`, `2990+`, `3014+`, etc.) are registered via `AddScript(...)` in `Mappings.cpp` without regenerating via `CppGen`.
  - Timeline/keyframe mutations coalesce continuous slider drags into Mine-imator's native history stack via `action_tl_ext_history` (`IntType(2948)`).

---

## 6. Asset & Media Subsystems

- **3D Model Importer (`Asset/MeshFiles.cpp`, `Scripts78.cpp`)**:
  - Supports `.obj` (+ `.mtl`), `.gltf` / `.glb`, and `.bbmodel` (Blockbench, including Blockbench 5.0+ separate groups).
  - Resolves and copies companion textures/buffers into the project folder (`ImportMeshFiles`), synthesizes LabPBR `_s` / `_n` maps when needed, and exposes per-material overrides (`ExtMatOverride`) in the Frame Editor.
- **Schematic Importers (`World/Builder.cpp`, `Scripts55.cpp`, `Scripts78.cpp`)**:
  - Supports legacy `.schematic`, Sponge v1/v2/v3 `.schem` (VarInt-decoded `BlockData` stream in `Builder.cpp`), and multi-region bit-packed `.litematic` files (`builder_read_schematic_litematic`).
- **Video & Export (`Asset/Sprite.cpp`, `Library/MovieLib.cpp`)**:
  - `Sprite.cpp` strips malformed PNG `iCCP` chunks and decodes timeline-synced video textures (`.mp4`, `.webm`, `.mov`, `.avi`, `.mkv`, `.gif`) via FFmpeg (`libavformat`/`libavcodec`/`libswscale`).
  - `MovieLib.cpp` supports FFmpeg 6/7/8 APIs, exporting `.mp4`, `.mov`, `.webm` (`libvpx-vp9` / `libvpx`), `.gif`, `.wmv`, and `.png` sequences.
- **3D Spatial Audio (`Asset/SpatialAudio.cpp`, `Gml/AudioFunc.cpp`, `Library/MovieLib.cpp`)**:
  - Custom real-time and offline DSP voice (`SpatialAudioDspVoice`) implementing distance attenuation, camera-basis panning / 5.1 surround downmix/mix, Doppler pitch shift, distance air muffling, biquad LPF/HPF/radio/megaphone filters, and Schroeder-style comb/allpass reverb.

---

## 7. Local Uncommitted WIP Architecture Preview

> **Note**: The modules below exist only in the local working tree and are **not** committed on `origin/master`:

- **`RendererBackend` + `VulkanContext` + `ShaderLoadVulkan` (`Render/RendererBackend.*`, `Render/VulkanContext.*`, `Asset/ShaderLoadVulkan.cpp`, `External/shaderc/`)**: Adds a third `e_gfx_VULKAN` backend alongside OpenGL and D3D11, runtime GLSL-to-SPIR-V compilation via `libshaderc`, and `VulkanSwapchain` presentation.
- **`AnimLayers` (`Asset/AnimLayers.*`)**: Multi-layer timeline animation stack supporting `Base` + additive/override layers, per-layer weight, mute/solo/lock, merge down, project JSON serialization, and history sync.
- **`ExternalRig` (`Asset/ExternalRig.*`, `External/ufbx.c/.h`)**: Skeletal hierarchy, skinning, morph targets, animation clip import, X-ray bone overlays/picking, and 2-bone analytic + N-bone FABRIK IK for `.fbx` / `.gltf` / `.glb` / `.bbmodel` rigs.
- **`Displacement` (`Render/Displacement.*`)**: Runtime 3D voxel/smooth PBR mesh displacement from normal/height maps with per-frame triangle/object budgets and caching.
