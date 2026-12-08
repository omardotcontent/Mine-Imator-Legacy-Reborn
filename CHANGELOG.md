# Changelog (`CHANGELOG.md`)

Notable changes in **Mine-Imator: Legacy Reborn**, based on repository history and published GitHub releases.

---

## `v1.1.2` (2026-12-09 — Windows Vulkan Startup Fix, Asset Import & Async Model Fixes, & Community Build Ports)

- **Windows Vulkan Startup & Swapchain Fixes**:
  - Fixed Windows startup order in `AppHandler.cpp` so selecting **Vulkan (Experimental)** initializes `VulkanContext` and loads Vulkan GPU resources/shaders *before* the `#if API_D3D11` block (previously D3D11 initialized first, causing Vulkan's `App->LoadResources()` call to early-return with null Vulkan shaders/textures and fail to open).
  - Fixed `ClampBackend` fallback on Windows (`RendererBackend.cpp`), matched `Shader.cpp` uniform stripping across Windows/Linux for SPIR-V SHA-256 cache parity, explicitly linked `Vulkan::Headers` in Windows CI CMake (`CMakeLists.txt`), and hardened `VulkanSwapchain::EnsureSwapchain` (`vkDeviceWaitIdle` before destroying old swapchains + `supportedCompositeAlpha` fallback).
- **`.miobject` & Mine-imator Asset Import Fixes**:
  - Replaced worker-thread `lib_unzip`/`StringType` calls in `AsyncLoader.cpp` with a pure-Qt `UnzipArchiveQt` helper and main-thread-captured `unzipBaseDir_`, eliminating concurrent unsynchronized mutations of Mine-imator's `StringType` table.
  - Guarded `temp_update_model_timeline_tree` (`Scripts65.cpp`) against deleting unkeyframed model part timelines while `.mimodel`/rig resources are still pending asynchronously.
  - Fixed `AsyncLoader::RefreshAfterResourceLoaded` ordering so model timelines bind `model_part` *before* rebuilding part shapes, and added missing refreshes for `shape_tex*`, `text_font`, `bench_settings->model`, `tl_update_scenery_part`, `temp_update_armor`, and timeline-level texture/font overrides.
  - Fixed `.zip` asset detection priority (preferring `.miproject`/`.miobject`/`.miparticles` over embedded `.mimodel`/schematics), deferred temp-extract cleanup until queued resources finish, stripped UTF-8 BOMs from JSON project/asset files, validated assets before recording undo history, and removed the duplicate `;` in `file_dialog_open_asset` / `window_drop_enter`.
- **Async Model Loading Reliability**:
  - Fixed accidental cancellation when dragging in the viewport/timeline and releasing over the bottom-right progress pill/drawer by requiring mouse press-start tracking on cancel & drawer buttons.
  - Fixed external model bundling when `saveFolder` is empty and ensured newly loaded scene & workbench models immediately become visible upon completion.
- **Ported from Mine-Imator Community Build (`v1.1.0`)**:
  - **Core Fixes**: Added `block_tile_entity_bed` for legacy schematic bed dye colors, increased `tl_update_ik` convergence passes (up to 3 with early exit) for chained IK targets, fixed camera lens gizmo scaling, and added scale-corrected Camera Frustum / DOF / Point Light / Spotlight range & fade visual guides.
  - **QoL Features**: Added **Recent projects search** bar on the startup screen, **Select locked parent** option in Interface settings & viewport picking, keyframeable **Camera Aspect multiplier** override (`TlExtData::cam_aspect`), and viewport **Overlays** toggles (`Transform controls`, `Object wireframes`, `Camera & light guides`) in the Gizmos/Overlays menu with `settings.midata` persistence.

---

## `v1.1.1` (2026-12-06 — Async Asset Loading, UI Scale & Viewport FOV, World Importer 26.3, & FMEA Hardening)

- **Non-Blocking Multi-Threaded Asset & Project Loading (`AsyncLoader`)**:
  - Replaced blocking freezes and modal loading popups with a multi-threaded background worker pool (`CppProject/Asset/AsyncLoader.hpp/.cpp`) and budgeted main-thread GPU upload (~6 ms/frame), letting you freely orbit, pan, walk around the viewport, and use the UI while projects and assets stream in and pop into the scene as each finishes.
  - Offloaded `.zip` extraction, `.miproject`/`.miobject`/`.miparticles` JSON parsing, `Gzip::Decompress` (schematics & `.meshcache`), FFmpeg audio decoding + waveform peak generation (`Sound::DecodeFileToPcm`), `ImportMeshFiles` bundling, and texture/companion image decoding (`LoadImageQuiet` -> zero-disk `Sprite(QImage)`) onto worker threads.
  - Added a non-blocking progress bar docked on the right side of the bottom shortcut bar (with a floating bottom-right fallback when hidden), taskbar progress sync, a click-to-expand queue details drawer with a **Cancel** button, generation-based cancellation on project switch/exit, and Save/Export/Autosave guards while loading is active.
- **Interface Scale, Custom Scale & Camera Sway Fix (Issue #81)**:
  - Fixed live interface scaling (`50%–300%`) and sanitized custom `settings.midata` scale values, improved fractional DPI auto-detection, fixed `< 1.0` UI clipping/double-scaling by blitting the logical-sized UI surface at `1:1` across OpenGL/Vulkan/D3D11, and anchored locked mouse movement to physical cursor coordinates with sub-pixel remainder accumulation to eliminate camera sway on fractional scales.
- **Viewport Work Camera FOV Control**:
  - Added a live `FOV 45°` pill to the viewport header next to camera bookmarks with click-to-open slider/textbox/presets (`20°–120°`, quick presets `30°/45°/60°/70°/90°/110°`), scroll-wheel ±5° stepping, and right/middle-click reset to `45°`.
- **Spot Gobos & Volumetric Cleanup**:
  - Fixed spotlight gobo specular tinting, Fog Volume gobo projection, Animation Layers blending, `g_tlExtDefault` fallback, `sprite_exists` safety, and `uGoboTexture` sampler state; removed dead legacy global *"Volumetric lights & halos"* strings while keeping 3D Fog Volumes and `.miproject` compatibility intact.
- **Branding & UI Polish**:
  - Fixed custom `spr_logo` sizing and centering across the Startup header and **About Mine-imator** popup, removed the subtitle text beneath the logo, and simplified the version display beside/below the logo to show only the release version (`v1.1.1`).
- **World Importer (Minecraft `26.3` + Selection & Rotation Overhaul)**:
  - Fixed Minecraft `26.1`–`26.3` world loading: reads `singleplayer_uuid` and prioritizes `players/data/` over legacy `playerdata/`, fixes player file timestamp sorting (newest-first instead of oldest-first), resolves `dimensions/minecraft/<dim>/region` per-dimension with legacy fallbacks, guards missing/short `spawn.pos`/`Pos`/`Rotation` NBT arrays, and adds uncompressed chunk (`compressionType == 3`) + bounds checks in `Region.cpp`.
  - Made block palette parsing version-agnostic across `id`/`Name`/`""` heterogeneous wrappers, `properties`/`Properties`, and `26.3` shorthand string palettes in both `World/Section.cpp` and `.nbt` structure loading (`Scripts25.cpp`), preserving 1:1 palette indexing on unknown entries, enforcing Release-mode bounds checks, and seeding true Minecraft Java default block states (`axis=y`, slab `type=bottom`, chest `type=single`, stairs/trapdoor `half=bottom`, bed `part=foot`, button/lever `face=wall`, door `hinge=left`, hopper/observer/rod/campfire/wall/mushroom defaults) whenever `26.3` omits default `"properties"`.
  - Fixed 1.18+ / `26.3` 4×4×4 biome expansion in `Section::ParseBiomePalettePreview`, fixed `Chunk::Mesh::vertexData[CHUNK_SECTIONS + 1]` heap buffer overflow, and fixed `openLoadRegions` divide-by-zero.
  - Overhauled `World/Preview.cpp` rotations and selection: restored the Y-flipped projection matrix (`m[1], m[5], m[9], m[13] *= -1`, matching `matrix_set`) in `GetWorldPosition()` and `Mode::RESIZE` so cursor picking, selection placement, resize, and zoom target the exact cursor location; fixed Wayland `Mode::ROTATE` virtual-wrap delta and cursor restoration; fixed HiDPI/Wayland `Mode::FLY` lock-center spin bug; refreshed depth cache on world/region load; fixed `Surface::GetDepth` Vulkan `[0, 1]` NDC parity; fixed `world_checker` Nether/End dimension parity; allowed 1×1×1 selections; and clamped selection Y to `[-64, 320]`.
- **Rendering & Shader Fixes (Water Caustics, Atmospheric Sky Fog, Foliage & Shadows)**:
  - **Underwater Block Caustics**: Added an opaque non-water depth/normal pass (`Tier1RenderOpaqueGBuffer`, gated by `g_tier1_skip_water_depth` when `caustics_enable` is active) and updated `shader_high_refraction.fsh` to project sun/moon caustics onto the actual 3D underwater blocks behind the water surface (with incidence, water-column depth, shadow luminance, and refraction alignment) rather than painting them onto the water surface itself.
  - **Atmospheric Sky Fog**: Wired vanilla sky fog (`background_fog_show`, `background_fog_sky`, `background_fog_color_final`, `background_fog_height`), Mie sun scatter (`project_render_fog_scatter`), and analytical exponential height mist (`project_render_height_fog*`) into `shader_high_atmo_sky.fsh` so fog no longer disappears when Atmospheric Sky is enabled.
  - **Close-Up Foliage & Shadow Stability**: Fixed OpenGL `textureQueryLod(s, uvLod).y` -> `.x` in `ShaderLoadOpenGL.cpp` so `GL_TEXTURE_LOD_BIAS` (including `-16` on transparent grass/leaves) is respected instead of mip-fading with distance, and disabled the automatic close-up near sun shadow cascade in `Scripts50.cpp` to eliminate camera-distance shadow cross-fading/popping and close-up grass self-shadowing artifacts.
- **Crash Fixes (`[FATAL ERROR] Invalid id ... in Find:86` during `project_reset` & project switching)**:
  - Guarded `particle_event_destroy` against destroyed `creator` timelines, destroyed `obj_particle` before timelines in `project_reset()`, detached global background texture refs prior to `obj_resource` destruction, moved `anim_layers_reset()` and `tl_ext_reset_all()` after object destruction, fixed infinite loop in `temp_particles_type_clear`, fixed copy-paste `background_ground_update_texture_material` call in `res_event_destroy`, and destroyed `sVar(model_file)` cleanly in `res_event_destroy`.
  - Fixed project-switching stale-ID crashes (projects with active/textured cameras, async audio/video loads, glTF rigs, open menus/previews, or workbench references): cleared stale `global::render_camera` in `render_done()` and `project_reset()` plus `instance_exists` guards in `shader_use()` and `render_start()` (preventing `background_sky_update_clouds` -> `draw_texture_start` -> `shader_use` from dereferencing a destroyed camera timeline during `project_reset`), cleared `global::armor_update`, `global::render_view_current`, `global::render_shadowless_point_list`, `g_render_vol_spot_shadow_tl`, drained `global::load_queue`, closed `popup_loading` and lingering `obj_menu`s/context menus, scrubbed all UI/timeline/preview/sortlist/bench_settings stale IDs, and cleaned up external rig/mesh/light/popup globals in `tl_ext_reset_all()`.
  - Fixed `recent_add()` sharing `project_thumbnail_image` with `obj_recent->thumbnail` (which caused freed sprite IDs on project switch), guarded `draw_recent` thumbnails with `sprite_exists` and balanced `clip_end()`, hardened `project_load_find_save_ids`, `app_update_cameras`, `popup_loading_draw`, `render_world`, `render_world_tl`, `sortlist_update`, `tab_properties_library`, `tab_properties_resources`, `temp_get_shape_tex*`, `view_draw`, and remaining C++ destructors (`Scripts1.cpp`) with `instance_exists`/`try-catch` guards.
  - Added Linux `<execinfo.h>` backtrace logging to `Printer::Fatal` (`Common.cpp`) so any future fatal error prints its call stack to `log.txt`.
- **Full-Project FMEA Remediations**:
  - Removed stale D3D11 embedded bytecode pairs (`world_checker.{vsh,fsh}.d3d`, `shader_clip.{vsh,fsh}.d3d`) for Windows/OpenGL shader parity.
  - Fixed real-time audio use-after-free on audio resource reload (`res_load_audio` now calls `audio_free_buffer_sound`).
  - Fixed odd-dimension `YUV420P` MP4/MOV/WebM export crashes in `MovieLib.cpp` (auto-aligns encoder dimensions to even multiples and guards null export surface).
  - Added `project_render_alpha_mode` to `history_copy_render_settings` and `!ext.gobo_tex_path.IsEmpty()` to `TlExtHasNonDefault`.
  - Fixed Linux `.deb` dependencies (removed obsolete `libzip4` and redundant bundled-lib deps) and bundled `libshaderc.so.1` + Vulkan SPIR-V shader cache in Linux CI packaging.

---

## `v1.1.0` (Committed on `master`)

- Vulkan graphics backend (`RendererBackend`, `VulkanContext`, `ShaderLoadVulkan`, `shaderc`, Windows packaged SPIR-V precompilation)
- Native Linux Wayland support (relative pointer, pointer constraints, HiDPI fractional scaling)
- Timeline Animation Layers (`AnimLayers`: additive/override blend modes, weights, mute/solo/lock, merge down)
- ExternalRig & `ufbx` skeletal rig/morph/animation import + 2-bone/FABRIK IK + Custom Model Bend Bone selector (`ExternalRig`, `ufbx`)
- 3D PBR Voxel/Smooth Displacement (`Displacement`) & Tier 1 PBR/GI/AtmoSky lighting suite
- Restored absolute grid snapping for rotation gizmos (PR #5)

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
