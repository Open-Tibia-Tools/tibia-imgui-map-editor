# Build Instructions

This project uses **vcpkg** (manifest mode via `ImguiMapEditor/vcpkg.json`) as its sole package manager and targets native **SDL3** + **`SDL_GPU`** (Vulkan / D3D12 / Metal) with precompiled **HLSL** shaders.

## Prerequisites

- CMake 3.25+
- C++20 compatible compiler (MSVC 2022, GCC 11+, Clang 14+)
- Git & Python 3 (for `tools/check_arch.py` and `tools/compile_shaders.py`)
- vcpkg (`VCPKG_ROOT` set or installed in a standard path such as `C:/vcpkg`)

---

## Building with vcpkg

vcpkg is automatically integrated via CMake's manifest mode (`ImguiMapEditor/vcpkg.json`).

### Windows (Ninja + Incremental Wrapper — Recommended)

From the repository root:

```powershell
# Fast dev x64 Release configure + build (app-only, IPO=OFF, shared %LOCALAPPDATA%\tme-cache, ccache, lld-link)
.\build_ninja.bat

# Full x64 Release build (all tests + benchmarks, IPO=ON, uncached)
.\build_ninja.bat --full

# Fast incremental builds & CTest runs (loads vcvarsall.bat automatically)
.\tools\build.ps1 TibiaMapEditorCore
.\tools\build.ps1 -App
.\tools\build.ps1 -AllTests -Headless -Test   # headless only (-LE gpu)
.\tools\build.ps1 -AllTests -Test             # all tests (requires Vulkan/D3D12/Metal adapter)
```

### Windows (CMake Presets / Visual Studio)

CMake auto-detects vcpkg via `VCPKG_ROOT` or common install locations (`C:/vcpkg`, `C:/src/vcpkg`, `%USERPROFILE%/vcpkg`, `%USERPROFILE%/source/repos/vcpkg`) when `CMAKE_TOOLCHAIN_FILE` is unset.

```powershell
cd ImguiMapEditor

# Configure & build via Ninja presets (use x64-Dev / build-dev for fast app-only builds)
cmake --preset x64-Dev
cmake --build --preset build-dev
cmake --preset x64-Release-Fast
cmake --build --preset build-release-fast

# Or generate/build directly
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
```

### Linux

Install SDL3 system development packages (Wayland, X11, Vulkan, DBus):

```bash
sudo apt-get update && sudo apt-get install -y \
  build-essential cmake ninja-build pkg-config \
  libwayland-dev wayland-protocols libxkbcommon-dev libdecor-0-dev \
  libegl-dev libgl-dev libvulkan-dev libdbus-1-dev libx11-dev libxext-dev \
  libxfixes-dev libxrandr-dev libxrender-dev libxinerama-dev libxcursor-dev \
  libxi-dev libxmu-dev libxtst-dev
```

Then configure and build with vcpkg:

```bash
export VCPKG_ROOT=/path/to/vcpkg

cmake -S ImguiMapEditor -B ImguiMapEditor/build -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake \
  -DCMAKE_BUILD_TYPE=Release

cmake --build ImguiMapEditor/build --parallel
```

Pass `-DTME_ENABLE_ARCH_OPTIMIZATIONS=ON` for local host-tuned optimized builds. Key build options:

- `TME_USE_LLD=ON`: use `lld-link` / `ld.lld` when available.
- `TME_ENABLE_ASAN=OFF`: enable sanitizer instrumentation (AddressSanitizer `/fsanitize=address` on MSVC, with STL `std::string`/`std::vector` annotations disabled for uninstrumented vcpkg library compatibility; AddressSanitizer + UndefinedBehaviorSanitizer `-fsanitize=address,undefined -fno-omit-frame-pointer` on GCC/Clang).
- `TME_CONSOLIDATE_TESTS=ON`: link tests via `Tests/TestEntry.h` (`TME_TEST_MAIN(<Name>)`) into 4 runners (`TmeEngineTestsRunner`, `TmeEngineGpuTestsRunner`, `TmeCoreTestsRunner`, `TmeCoreGpuTestsRunner`) with per-test aliases and `ENGINE_ONLY` support (`OFF` builds standalone executables).
- `TME_BUILD_GPU_TESTS=ON`: enable `gpu`-labeled tests (set `OFF` for headless-only sanitizer builds).
- `TME_EXCLUDE_TESTS_FROM_ALL=OFF`: set `ON` for app-only dev builds (`x64-Dev`, default `build_ninja.bat`).
- `TME_UNITY_BUILD=OFF`: opt-in Unity build experiment.

Asset syncing (`TibiaMapEditorAssets`) uses `tools/sync_assets.py` (stat-cached, preserves mtimes).

---

## Offline HLSL Shader Workflow (`sdl3-shadercross`)

Runtime graphics use native `SDL_GPU` pipelines backed by precompiled shaders:

- **HLSL sources**: `ImguiMapEditor/shaders/src/*.hlsl` (and `tile_indicators.hlsli`)
- **Compiled outputs**: `ImguiMapEditor/shaders/compiled/{spv,dxil,msl}/`
- **Reflection metadata**: `ImguiMapEditor/Rendering/Resources/ShaderMetadata.h`

`vcpkg.json` builds `sdl3-shadercross` as a host tool (`shadercross` / `shadercross.exe`). After editing any `.hlsl` / `.hlsli` file, regenerate the compiled shaders and metadata header:

```powershell
python tools/compile_shaders.py
```

Verify shader artifacts and source hashes are up to date (also run by `python tools/check_arch.py`):

```powershell
python tools/compile_shaders.py --check
```

---

## Running Tests

Tests are registered with CTest:

- **Headless tests (`-LE gpu`)**: run anywhere without a GPU adapter:
  ```powershell
  .\tools\build.ps1 -AllTests -Headless -Test
  # or directly:
  ctest --test-dir build-ninja -LE gpu --output-on-failure
  ```
- **All tests (including `gpu`-labeled tests)**: require a working Vulkan, D3D12, or Metal GPU adapter:
  ```powershell
  .\tools\build.ps1 -AllTests -Test
  # or directly:
  ctest --test-dir build-ninja --output-on-failure
  ```
- **AddressSanitizer (local UAF / buffer-overflow checks)**: runs headless tests with `TME_ENABLE_ASAN=ON` (`TME_BUILD_GPU_TESTS=OFF`, `TME_USE_LLD=OFF`):
  ```powershell
  .\tools\build.ps1 -ASan -AllTests -Headless -Test
  .\tools\build.ps1 -ASan BrushCoreTests -Test

  # Or via CMake presets (from ImguiMapEditor/):
  cmake --preset x64-ASan
  cmake --build --preset build-asan
  ctest --preset test-asan-headless
  ```

---

## Dependencies

| Library / Tool | Purpose |
|----------------|---------|
| SDL3 | Windowing, input, native file dialogs, and `SDL_GPU` (Vulkan / D3D12 / Metal) |
| sdl3-shadercross | Host tool for offline HLSL -> SPIR-V / DXIL / MSL shader compilation |
| Dear ImGui (`v1.93.1-docking`) | UI via `imgui_impl_sdl3` + `imgui_impl_sdlgpu3` |
| FreeType | Font rasterization for Dear ImGui |
| GLM | Math library |
| spdlog | Logging |
| nlohmann_json / tomlplusplus / pugixml | JSON, TOML, and XML parsing |
| LZ4 / ZLIB / LibLZMA | Compression |
| Boost | Header-only utilities (`iostreams`, `filesystem`, `circular_buffer`) |
| stb | Image loading |
| magic_enum / fmt | Enum reflection and string formatting |

---

## Output

- **Windows (`build_ninja.bat`)**: `build-ninja/TibiaMapEditor.exe`
- **Windows (CMake / VS)**: `ImguiMapEditor/build/Release/TibiaMapEditor.exe`
- **Linux**: `ImguiMapEditor/build/TibiaMapEditor`
