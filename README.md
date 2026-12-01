# Mine-imator: Legacy Reborn Build

<p align="center">
  <img src="https://www.mineimatorforums.com/uploads/monthly_2021_08/image.png.4699187f1f02be8222a5bf5100c1738f.png" width="800" alt="Mine-imator Banner"/>
  <br/><br/>
  <img src="https://www.mineimatorforums.com/uploads/monthly_2023_03/336815532_programview.png.9212aa1f6d1bed63411408aa5e905ce0.png" width="800" alt="Program View"/>
</p>

**Mine-imator: Legacy Reborn Build** is an unofficial enhanced edition of Mine-imator created and maintained by **OmarDotContent**, built on top of **Mine-imator 2.0.2 Continuation Build (1.0.15 Alpha 1)** with **Minecraft 26.3** assets.

This project brings the lightweight single-pass pre-2.0 render pipeline back to life, optimized to run smoothly on weaker and older hardware while integrating modern visual shaders, PBR materials, 3D model/video/spatial-audio tooling, and workflow improvements.

---
**THIS WHOLE PROJECT IS MADE FOR FUN AND FOR PERSONAL USAGE BUT I WANTED TO SHARE IT, THE FEATURES AND CHANGES WERE MADE WITH AI**

## Documentation Index

- [PROJECT.md](./PROJECT.md) - Overview, versioning, platform targets, full feature list, and compatibility notes
- [ARCHITECTURE.md](./ARCHITECTURE.md) - Technical architecture, render pipeline, cross-API shaders, and subsystems
- [ROADMAP.md](./ROADMAP.md) - `origin/master` status vs. active local WIP and upcoming milestones
- [CHANGELOG.md](./CHANGELOG.md) - Release and commit history (`v1.0.0`, `v1.1.0`, and recent `master` updates)
- [CONTRIBUTING.md](./CONTRIBUTING.md) - C++-first contributor rules, shader parity, and testing guidelines
- [AGENTS.md](./AGENTS.md) - Instructions for AI coding agents (plus Antigravity skills in [`.agents/skills/`](./.agents/skills/))

## Features and Highlights

### Performance and Core Pipeline
- **Pre-2.0 Render Pipeline**: Restored single-pass renderer without slow sample accumulation, optimized for weaker and older hardware.
- **Anti-Aliasing and Sharpening**: Supersampling (SSAA), configurable FXAA edge threshold, and Contrast Adaptive Sharpening (CAS).
- **Static Shadow Map Caching**: Caches sun, spot, and point shadow depth maps when the scene is static for major viewport FPS gains.
- **Viewport and Auto-Save Controls**: Unlimited viewport FPS or custom FPS cap (15 to 360), unfocused background FPS limit, 25% to 200% viewport render scale, compact FPS/stats HUD, auto-save, and precompiled D3D11 shader caching on Windows.

### Lighting, Materials and Atmosphere
- **LabPBR 1.3 and SEUS PBR Support**: Normal, roughness, metallic, emissive, baked AO, foliage light bleeding, and Parallax Occlusion Mapping (POM).
- **Object Light Emission (HDR Emissive Light)**: Any object can emit dynamic colored 3D light with optional shadows and scatter boost.
- **Volumetrics and Sky**: 3D Volume objects (Fog, 3D Cloud Volume, Light Beam) with volume shadow casting, volumetric spotlight cones and point halos, atmospheric fog scatter, height mist, and volumetric sky clouds (WIP on `master`).
- **Shadows and Gobos**: Up to 16K sun shadow maps, contact shadows, drifting cloud shadows, stained-glass colored shadows, and spotlight gobos (procedural patterns or custom image/video textures).
- **Ambient and Rim Lighting**: Hemisphere sky/ground bounce lighting, Fresnel rim/backlight highlighting, specular highlights, and night desaturation.

### Visual Effects and Post-Processing
- **Reflections and Water**: Screen Space Reflections (SSR), multi-bounce real-time Planar Mirrors (with optional blur and reflection pass toggles), animated water ripples, and global rain wetness/puddles.
- **Camera Effects**: Global HDR bloom, anamorphic lens flare, sun lens flare, sun god rays, velocity motion blur, radial zoom blur, anime speed lines, and weather precipitation with camera lens drops.
- **Stylized Modes and Grading**: Cel-shading and Sobel ink edge outlines, Retro PS1/VHS FX (pixelation, Bayer dithering, CRT scanlines/curvature, VHS jitter/bleed), tone mapping (Classic, Reinhard, ACES Filmic, AgX), white balance, lift grading, chromatic aberration, film grain, and vignette.

### Models, Schematics, Video and Audio
- **Custom Model Support**: Import `.obj` (+ `.mtl`), `.gltf` / `.glb`, and Blockbench `.bbmodel` models with per-timeline, per-material PBR overrides.
- **Schematic and World Data**: Import `.schematic`, Sponge `.schem` (v1/v2/v3), and multi-region `.litematic` schematics alongside Minecraft 26.3 assets.
- **Video and Export**: Video/GIF textures, 3D Video Placer with synced audio track, FFmpeg 6/7/8 support, and WebM (VP9) and Animated GIF export alongside MP4, MOV, WMV, and PNG sequences.
- **3D Positional / Spatial Audio**: World-space audio with range, falloff, Doppler shift, distance muffling, LPF/radio/megaphone filters, reverb presets, and 5.1 surround movie export.

### Animation and Workflow
- **Animation Modifiers**: Non-destructive procedural Shake/Wiggle, Sine Wave/Hover, Continuous Spin, and Pulse/Bounce (with squash and stretch).
- **Timeline and Viewport Tools**: Scale/stretch keyframes, 3D onion skinning, 5 work camera bookmarks, color picker eyedropper, composition guides, Quick Render screenshot (F2), and per-category gizmo visibility toggles.

---

## Downloads and Releases

Pre-compiled binary packages for **Windows (x64)** and **Linux (x86_64)** are available on the [Releases Page](https://github.com/omardotcontent/Mine-Imator-Legacy-Reborn/releases) (`v1.0.0` is currently published; `v1.1.0+` changes are on `master`).

- **Windows**: Launch `Mine-imator-Legacy-Reborn.exe` from the extracted portable folder or use the Inno Setup installer. Legacy Reborn uses its own installer and application identity so it can coexist with stock Mine-imator.
- **Linux**: Portable `.tar.gz`, Debian/Ubuntu `.deb` (`mine-imator-legacy-reborn`, user data in `~/Mine-imator-Legacy-Reborn/`), and GHCR container package (`ghcr.io/omardotcontent/mine-imator-legacy-reborn`).

---

## Building from Source

Legacy Reborn compiles directly from the native C++17 / Qt 5.15 sources in `CppProject/` (including hand-edited extensions in `CppProject/Generated/`).

### Quick Build (Linux)
```bash
sudo apt-get update
sudo apt-get install -y cmake ninja-build clang g++ qtbase5-dev qtbase5-dev-tools \
    libgl1-mesa-dev libomp-dev zlib1g-dev libzip-dev libfreetype6-dev \
    libopenal-dev libavcodec-dev libavformat-dev libavutil-dev \
    libswscale-dev libswresample-dev pkg-config

cmake -B build -S CppProject -G Ninja -DCMAKE_BUILD_TYPE=Release -DCI_BUILD=ON
cmake --build build -j$(nproc)
```

For Windows and detailed setup instructions, see [CppProject/BUILD.md](./CppProject/BUILD.md) and [`.github/workflows/release.yml`](./.github/workflows/release.yml).

---

## Compatibility and License Status

- Projects save using Continuation Build's format (`FORMAT_CTB_106`) plus Legacy Reborn extensions. Projects will not open in vanilla Mine-imator 2.0.2, and other builds will ignore Legacy Reborn custom objects, shaders, and settings. Back up projects before opening them across builds.
- The repository currently does not include a root `LICENSE` file.

---

## Credits and Acknowledgments

- **Mine-imator Original Creator**: [David Andrei (stuffbydavid)](https://github.com/stuffbydavid) (https://www.mineimator.com)
- **Continuation Build & Community Contributors**: mbandersmc, Nimi, and the Mine-imator community.
- **Legacy Reborn Build**: Maintained and developed by **OmarDotContent**.
