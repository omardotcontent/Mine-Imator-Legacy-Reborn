# Building Mine-Imator: Legacy Reborn (`CppProject/BUILD.md`)

**Mine-Imator: Legacy Reborn** builds directly from the C++17 / Qt 5.15 sources in `CppProject/` using CMake.

> **Supported Target Platforms**: Windows (`x64`, Direct3D 11) and Linux (`x86_64`, OpenGL 4.3). macOS is not supported by release CI.

---

## Recommended Build (`-DCI_BUILD=ON`)

Using system / package-manager dependencies (`CI_BUILD=ON`) is the primary and tested way to build Legacy Reborn (matching [`.github/workflows/release.yml`](../.github/workflows/release.yml)).

### Linux (Ubuntu 22.04+ / Debian)

#### 1. Install Dependencies
```bash
sudo apt-get update
sudo apt-get install -y \
  clang cmake ninja-build pkg-config \
  qtbase5-dev qtbase5-dev-tools \
  libgl1-mesa-dev libomp-dev \
  zlib1g-dev libzip-dev libfreetype6-dev \
  libopenal-dev libavcodec-dev libavformat-dev \
  libavutil-dev libswscale-dev libswresample-dev
```

#### 2. Configure & Build
Run from the repository root (`Mine-imator/`):
```bash
cmake -B build -S CppProject -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCI_BUILD=ON
cmake --build build -j$(nproc)
```
*(Optional: add `-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++` to match Linux CI.)*

#### 3. Runtime Datafiles
To run `build/Mine-imator` directly from the build folder, copy `Data` and `Particles`:
```bash
cp -r GmProject/datafiles/Data build/
cp -r GmProject/datafiles/Particles build/
```

---

### Windows (x64, MSVC 2022 + vcpkg)

#### 1. Prerequisites
- **Visual Studio 2022** with *Desktop development with C++*
- **CMake** (`3.18+`)
- **Qt 5.15** (`5.15.2+` / `win64_msvc2019_64`) in `PATH` / `CMAKE_PREFIX_PATH`
- **vcpkg** dependencies:
  ```powershell
  vcpkg install zlib libzip freetype openal-soft --triplet x64-windows
  ```
- **FFmpeg (6/7/8 shared GPL build)**: e.g. `ffmpeg-master-latest-win64-gpl-shared.zip` from [BtbN/FFmpeg-Builds](https://github.com/BtbN/FFmpeg-Builds/releases), extracted to `$env:FFMPEG_DIR`.

#### 2. Configure & Build
```powershell
cmake -B build -S CppProject -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_INSTALLATION_ROOT/scripts/buildsystems/vcpkg.cmake" `
  -DCI_BUILD=ON `
  -DFFMPEG_DIR="$env:FFMPEG_DIR"

cmake --build build --config Release -j
```
The output executable is named `Mine-imator-Legacy-Reborn.exe` under `build/Release/`.

#### 3. Stage Runtime Files & Precompile Shader Cache (Optional)
1. Run `windeployqt.exe --release --no-translations --compiler-runtime <dist>\Mine-imator-Legacy-Reborn.exe`.
2. Copy DLLs from `$env:FFMPEG_DIR\bin\*.dll`, vcpkg `bin\*.dll`, and `Installer\Windows\vcomp140_x64.dll` (as `vcomp140.dll`).
3. Copy `GmProject\datafiles\Data` and `GmProject\datafiles\Particles` next to the executable.
4. Precompile Direct3D 11 shaders and smoke-test startup (`#if OS_WINDOWS`):
   ```powershell
   .\Mine-imator-Legacy-Reborn.exe --prepare-shader-cache
   .\Mine-imator-Legacy-Reborn.exe --check-startup
   ```

---

## CMake Options & Notes

- **`CI_BUILD`** (default `OFF`):
  - `ON`: uses system `pkg-config` (Linux), `vcpkg` + `FFMPEG_DIR` (Windows).
  - `OFF`: falls back to upstream Mine-imator's legacy `DEV_DIR` (`C:\Dev` on Windows, `~/Dev` on Linux) and `CppProject/External/` static libraries if present, or Linux system FFmpeg/FreeType/OpenAL when `~/Dev/Qt/...` is absent.
- **`MAC_LINUX_RELEASE`** (default `1`): compiles Linux builds with `-O3 -DNDEBUG -DRELEASE_MODE=1`. Set `-DMAC_LINUX_RELEASE=0` when debugging shaders locally (loads `.vsh`/`.fsh` from `ASSETS_DIR` with hot-reload instead of embedded Qt resources).
- **Embedded Resources (`BuildResources.cmake`)**:
  - Embeds shaders/icons from `CppProject/Asset/` and sprite frames from `GmProject/sprites/` matching `AddSprite(...)` counts in `CppProject/Generated/Mappings.cpp`.
  - Never re-run `CppGen` indiscriminately over `CppProject/Generated/`, as Legacy Reborn edits generated C++ files directly.
