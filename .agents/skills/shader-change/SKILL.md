---
name: shader-change
description: >-
  Use when adding, editing, compiling, or auditing HLSL shaders (.hlsl/.hlsli),
  ShaderMetadata.h reflection, compiled SPIR-V/DXIL/MSL artifacts, manifest.json,
  or SDL_GPU pipelines in ImguiMapEditor/shaders/ and ImguiMapEditor/Rendering/.
---

# Adding or Editing an HLSL Shader

1. **Edit source only**: modify files under `ImguiMapEditor/shaders/src/`.
   - 8 graphics programs: `color_overlay`, `light_overlay`, `minimap`, `silhouette_overlay`, `sprite_batch`, `tile_batch`, `floor_fade`, `tile_mask_overlay`.
   - 1 compute shader: `tile_patch.comp.hlsl`.
   - Shared include: `tile_indicators.hlsli`.
   - Never hand-edit `ImguiMapEditor/shaders/compiled/**`, `manifest.json`, or `ImguiMapEditor/Rendering/Resources/ShaderMetadata.h`.
2. **Respect `tools/compile_shaders.py` constraints**:
   - Keep `cbuffer` fields strictly within supported scalar/vector/matrix types and 16-byte aligned; mirror exact byte layout and padding in C++ uniform structs.
   - Keep graphics `num_storage_textures == 0` and MSL entry point `main0` (HLSL entry point `main`).
   - If adding a **new** shader program or compute shader, register it in `SHADER_PROGRAMS` or `COMPUTE_SHADERS` in `tools/compile_shaders.py` and match `ShaderId` / `ComputeShaderId` order.
3. **Compile & verify**:
   ```powershell
   # Locate shadercross via $env:SHADERCROSS, build*/vcpkg_installed/.../tools/sdl3-shadercross/shadercross.exe, or PATH:
   python -B tools/compile_shaders.py
   python -B tools/compile_shaders.py --check
   python -B tools/check_arch.py
   ```
   If `shadercross` is absent locally, `--check` falls back to SHA-256 hash/manifest verification (not a full recompile comparison) - report that explicitly.
4. **Update C++ pipeline & parity**:
   - Update `GpuPipelineCache` / `GpuShaderLoader` / owning pass using RAII handles from `ImguiMapEditor/Rendering/Core/GpuHandles.h`.
   - If tile/item rendering changed, keep `ChunkRenderingStrategy::renderCached()` (`tile_batch`) and `renderDynamic()` (`sprite_batch`) pixel-identical.
   - Verify with GPU tests when an adapter is available:
     ```powershell
     .\tools\build.ps1 RenderCacheParityTests TileIndicatorGpuParityTests SdlGpuValidationAndLifecycleTests -Test
     ```
