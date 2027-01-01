# AGENTS.md - Rendering Layer (`ImguiMapEditor/Rendering/`)

Native `SDL_GPU` + HLSL rendering pipeline (100% ImGui-free). Inherits root [AGENTS.md](../../AGENTS.md).

- **Zero Workarounds & Zero Technical Debt (non-negotiable)**: workarounds, symptom-masking guards, shadow booleans, dead enum/fallback/shader branches, dual sources of truth, and "temporary" band-aids are strictly forbidden. When a rendering or GPU bug originates from technical debt, refactor the root cause and delete the debt outright; reviewers block violations as `[P0]`/`[P1]`.
- **Hard isolation**: zero `<imgui.h>`, zero `UI/`, `Presentation/`, `Controllers/`, or `Application/` includes/refs. Keep all `SDL_GPU` calls, uploads, and ImGui interactions on the **main thread**; background threads only decode files/sprites into `SpriteLoadQueue` drained by `SpriteAsyncLoader::process()`.
- **RAII & handles**: never manage raw `SDL_GPU*` resources manually; reuse `Rendering/Core/GpuHandles.h`, `GpuDevice`, `GpuRenderTarget`, `GpuTexture`, `GpuStagingRing`, and `SpriteUploadStager`.
- **Golden rendering parity**: `ChunkRenderingStrategy::renderCached()` (`tile_batch`) and `renderDynamic()` (`sprite_batch`) **must stay pixel-identical**. Update both when changing tile/item rendering and verify with `RenderCacheParityTests`.
- **Render loop = no-allocation zone**: reuse pre-allocated buffers, `GpuStagingRing`, `FrameDataCollector`, and `OverlayCollector`; batch by atlas page via `SpriteBatch` / `Rendering/Utils/SpriteEmitter.h`.
- **Camera & parallax**: `ViewCamera` (`Rendering/Camera/ViewCamera.cpp`) keeps a **floor-independent** view matrix. Diagonal floor offsets live solely in `Core::FloorIterator::getFloorOffset(current_floor, tile_z)`.
- **Shaders** (`ImguiMapEditor/shaders/src/`): **8** graphics (`tile_batch`, `sprite_batch`, `color_overlay`, `light_overlay`, `minimap`, `silhouette_overlay`, `floor_fade`, `tile_mask_overlay`), **1** compute (`tile_patch.comp.hlsl`), and shared include `tile_indicators.hlsli`. Run `python -B tools/compile_shaders.py` (never hand-edit `shaders/compiled/**`, `manifest.json`, or `Rendering/Resources/ShaderMetadata.h`). Missing shaders/pipelines are fatal.
- **Sprites**: `UiOutfitSpriteCompositor` and `UiSpriteFactory` live under `Rendering/Sprites/` (there is no `ItemCompositor`).
