---
name: shader-parity
description: >-
  Write, modify, and audit Mine-Imator: Legacy Reborn shaders across OpenGL
  (Linux) and Direct3D 11 (Windows), including // static uniforms, #include
  expansion, and stale Compiled/*.d3d cache handling. Use whenever touching files
  in CppProject/Asset/Shaders/ or Shader*.cpp.
---

# Shader Parity (OpenGL + Direct3D 11)

All shaders in `CppProject/Asset/Shaders/` are authored in GLES 1.0-style `.vsh` and `.fsh` files (with optional `.glsl` includes) and loaded by `CppProject/Asset/Shader.cpp`, `ShaderLoadOpenGL.cpp`, and `ShaderLoadD3D11.cpp`.

## 1. Check the D3D11 Precompiled `.d3d` Trap (CRITICAL)

In `CppProject/Asset/ShaderLoadD3D11.cpp`:
```cpp
const bool haveEmbeddedPair = useCache && !prepareCache
    && QFile::exists(vsCacheName) && QFile::exists(fsCacheName);
```
If **both** `CppProject/Asset/Shaders/Compiled/<name>.vsh.d3d` and `<name>.fsh.d3d` exist, Windows D3D11 loads the embedded `.d3d` bytecode instead of recompiling your modified `.vsh`/`.fsh` at runtime (unless `--prepare-shader-cache` precompiles `Data/ShaderCache/*.cso`).

**Rule**: Whenever you modify `<name>.vsh`, `<name>.fsh`, or an included `.glsl` file used by `<name>`, check `CppProject/Asset/Shaders/Compiled/`. Remove stale `.d3d` blobs for modified shaders if you cannot regenerate D3D11 bytecode on Windows, just as `v1.1.0` did.

## 2. `#include` Expansion Rules

`Shader::Load()` in `CppProject/Asset/Shader.cpp` expands fragment includes matching:
```glsl
#include "some_helper.glsl"
```
- Only `[a-zA-Z0-9_]+\.glsl` filenames in the same `Shaders/` directory are matched.
- Expansion happens **before** uniform parsing (`LoadCodeCommon`), so any `uniform` or `// static` declarations inside an included `.glsl` file are parsed identically for both OpenGL and D3D11.

## 3. Uniforms & Batching Rules

- **`// static` uniforms**: Add `// static` after scene/pass-constant uniforms (`uniform vec4 uFoo; // static`) so they go into `StaticBuffer` (`b0`) in D3D11 and standard uniforms in OpenGL, rather than wasting per-object SSBO/ObjectBuffer slots.
- **Per-object uniforms**: Omit `// static` only for batched per-draw vertex-buffer uniforms (`VERTEX_BUFFER` format with `useBatching = true`).
- **Caps & structs**: Keep uniform sizes aligned cleanly and respect `MAX_BATCH_BUFFER_SIZE` (`64 KB` on D3D11, `100 KB` on OpenGL).

## 4. GLES -> HLSL Regex Compatibility (`ShaderLoadD3D11.cpp`)

`ShaderLoadD3D11.cpp` translates GLES code using regex substitutions rather than a full AST parser. Follow these conventions so HLSL `D3DCompile` (`vs_4_0` / `ps_4_0`) never breaks:

1. **Loops**: `ShaderLoadD3D11.cpp` rewrites `for (init; i < N; inc)` using a strict regex expecting an alphabetic single-token loop counter (`[a-zA-Z]+`) and simple increment (`++`). Stick to canonical `for (int i = 0; i < count; i++)` (avoid `i += 2`, comma expressions, or underscores in `for` loop counters).
2. **Functions**: User-defined helper functions must put return type, name, and parameter list on one line at column 0 (`vec3 myFunc(vec3 a)\n{`) so the regex injects `Vars _vars` / `Attrs _attrs` properly.
3. **Avoid 1-arg `atan(y_over_x)`**: `atan` is globally replaced with `atan2`; always use 2-argument `atan(y, x)`.
4. **Vector/matrix constructors**: Standard `vec2(...)`, `vec3(...)`, `vec4(...)`, `mat3(...)` forms are mapped to `float2_`/`float3_`/`float4_`/`float3x3_` helpers, while matrix multiplications `M * expr;` are rewritten to `mul(M, expr)`. Keep matrix multiplications as clean `mat * vec` expressions ending with `;` or clear parentheses.
5. **Reserved HLSL identifiers**: Never name shader variables or functions `sample`, `point`, `line`, `linear`, `centroid`, `matrix`, `vector`, `texture`, `half`, `min16float`, etc.
6. **Fragment outputs**: Use `gl_FragColor` (single target) or contiguous `gl_FragData[0]`, `gl_FragData[1]`, ... (MRT).

## 5. Verification Checklist

1. Build locally with `cmake --build build -j$(nproc)` so `BuildResources.cmake` embeds updated `.vsh`/`.fsh`/`.glsl` into `index.qrc`.
2. Re-read any modified shader checking every rule in Section 4 (especially loops, helper function signatures, `atan`, reserved HLSL words, and `Compiled/*.d3d`).
3. If targeting the local WIP Vulkan backend (`ShaderLoadVulkan.cpp` / `shaderc`), verify GLSL 450/Vulkan compatibility separately.
