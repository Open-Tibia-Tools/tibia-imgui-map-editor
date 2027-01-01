#include "Core/TileIndicatorTypes.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Tests/GpuTestContext.h"
#include "UI/Utils/IconTextureCache.h"
#include "UI/Utils/ImGuiTexture.h"
#include "Tests/TestEntry.h"

#include <SDL3/SDL_gpu.h>
#include <cstdint>
#include <filesystem>
#include <imgui.h>
#include <imgui_impl_sdlgpu3.h>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

void require(bool condition, const std::string &msg) {
  if (!condition) {
    throw std::runtime_error(msg);
  }
}

struct ScopedCurrentPath {
  fs::path original;
  fs::path tempRoot;

  ScopedCurrentPath(const fs::path &root, const fs::path &target)
      : original(fs::current_path()), tempRoot(root) {
    fs::create_directories(target);
    fs::current_path(target);
  }

  ~ScopedCurrentPath() {
    std::error_code ec;
    fs::current_path(original, ec);
    ec.clear();
    fs::remove_all(tempRoot, ec);
  }
};

void testImGuiRenderIcon(TestSupport::GpuTestContext &ctx,
                         const MapEditor::UI::IconTextureCache::IconInfo &icon) {
  using namespace MapEditor::Rendering;
  constexpr int kSize = 64;
  SDL_GPUDevice *raw_dev = ctx.device().handle();

  GpuRenderTarget target(raw_dev);
  target.setClearColorHint(0.0f, 0.0f, 0.0f, 0.0f);
  require(target.resize(kSize, kSize), "GpuRenderTarget::resize failed");

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO &io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.DisplaySize = ImVec2(static_cast<float>(kSize), static_cast<float>(kSize));
  io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
  io.DeltaTime = 1.0f / 60.0f;

  ImGui_ImplSDLGPU3_InitInfo init_info{};
  init_info.Device = raw_dev;
  init_info.ColorTargetFormat = GpuRenderTarget::FORMAT;
  init_info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
  require(ImGui_ImplSDLGPU3_Init(&init_info), "ImGui_ImplSDLGPU3_Init failed");

  ImGui_ImplSDLGPU3_NewFrame();
  ImGui::NewFrame();
  ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
  ImGui::SetNextWindowSize(
      ImVec2(static_cast<float>(kSize), static_cast<float>(kSize)));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  ImGui::Begin("BrushIconGpuTest", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                   ImGuiWindowFlags_NoBackground);
  ImGui::Image(MapEditor::UI::toImTextureId(icon.texture),
               ImVec2(static_cast<float>(kSize), static_cast<float>(kSize)));
  ImGui::End();
  ImGui::PopStyleVar(2);
  ImGui::Render();

  SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
  ImGui_ImplSDLGPU3_PrepareDrawData(ImGui::GetDrawData(), cmd);
  const SDL_GPUColorTargetInfo color_target =
      target.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 0.0f, true);
  SDL_GPURenderPass *pass =
      SDL_BeginGPURenderPass(cmd, &color_target, 1u, nullptr);
  require(pass != nullptr, "SDL_BeginGPURenderPass failed");
  ImGui_ImplSDLGPU3_RenderDrawData(ImGui::GetDrawData(), cmd, pass);
  SDL_EndGPURenderPass(pass);
  ctx.submitAndWait(cmd);

  std::vector<uint8_t> rgba;
  require(GpuReadback::downloadTextureRgba(ctx.device(), target.texture(),
                                           static_cast<uint32_t>(kSize),
                                           static_cast<uint32_t>(kSize), rgba),
          "GpuReadback::downloadTextureRgba failed for BrushSettings icon");
  size_t lit_pixels = 0;
  for (size_t i = 0; i < rgba.size(); i += 4u) {
    if (rgba[i + 3u] > 0u &&
        (rgba[i + 0u] > 0u || rgba[i + 1u] > 0u || rgba[i + 2u] > 0u)) {
      ++lit_pixels;
    }
  }
  require(lit_pixels > 0u,
          "Expected rendered icon pixels in SDL_GPU ImGui target");

  ImGui_ImplSDLGPU3_Shutdown();
  ImGui::DestroyContext();
}

void testRelativeLoadFromNestedWorkingDir(
    MapEditor::Rendering::GpuDevice &device) {
  const fs::path tempRoot =
      fs::temp_directory_path() / "tme_icon_cache_cwd_test";
  const fs::path nestedCwd = tempRoot / "level1" / "level2";
  ScopedCurrentPath guard(tempRoot, nestedCwd);

  MapEditor::UI::IconTextureCache relCache;
  relCache.loadAll("assets/png", &device);

  auto optionalBorder = relCache.getIcon("optional_border");
  require(optionalBorder.texture.isValid(),
          "Optional border icon should load via relative path from nested cwd");
  require(optionalBorder.width > 0 && optionalBorder.height > 0,
          "Optional border icon dimensions should be > 0");

  auto eraser = relCache.getIcon("eraser");
  require(eraser.texture.isValid(),
          "Eraser icon should load via relative path from nested cwd");
  require(eraser.width > 0 && eraser.height > 0,
          "Eraser icon dimensions should be > 0");

  std::cout << "Nested working directory icon cache fallback test OK"
            << std::endl;
}

void testPNGIconCacheLoading() {
  TestSupport::GpuTestContext ctx(true);

  MapEditor::UI::IconTextureCache cache;
  fs::path projectRoot = BRUSH_SETTINGS_TESTS_SOURCE_DIR;
  fs::path assetsDir = projectRoot.parent_path() / "assets" / "png";

  std::cout << "[Test] Loading assets from resolved dir: "
            << assetsDir.string() << std::endl;
  cache.loadAll(assetsDir.string(), &ctx.device());

  auto eraserInfo = cache.getIcon("eraser");
  require(eraserInfo.texture.isValid(), "Eraser icon texture should be loaded");
  require(eraserInfo.width > 0 && eraserInfo.height > 0,
          "Eraser icon dimensions should be > 0");

  auto pzInfo = cache.getIcon("protection_zone");
  require(pzInfo.texture.isValid(), "PZ icon texture should be loaded");

  auto npcSpawnInfo = cache.getIcon("place_npc_spawn");
  require(npcSpawnInfo.texture.isValid() && npcSpawnInfo.width == 32 &&
              npcSpawnInfo.height == 32,
          "place_npc_spawn 32x32 icon texture should be loaded");

  for (const auto ind : {
           MapEditor::Core::TileIndicatorType::DoorNormal,
           MapEditor::Core::TileIndicatorType::DoorNormalAlt,
           MapEditor::Core::TileIndicatorType::DoorLocked,
           MapEditor::Core::TileIndicatorType::DoorQuest,
           MapEditor::Core::TileIndicatorType::DoorMagic,
           MapEditor::Core::TileIndicatorType::DoorArchway,
           MapEditor::Core::TileIndicatorType::DoorWindow,
           MapEditor::Core::TileIndicatorType::DoorHatchWindow,
       }) {
    const auto smallInfo = cache.getSmallIndicatorIcon(ind);
    require(smallInfo.texture.isValid() && smallInfo.width == 16 &&
                smallInfo.height == 16,
            "Door small indicator icon texture should load at 16x16");
  }

  testImGuiRenderIcon(ctx, eraserInfo);
  testRelativeLoadFromNestedWorkingDir(ctx.device());

  cache.clear();
  require(!cache.getSmallIndicatorIcon(
                    MapEditor::Core::TileIndicatorType::DoorNormal)
               .texture.isValid(),
          "cache.clear() must clear cached small indicator icons");
  ctx.assertZeroValidationErrors();
  std::cout << "PNG Icon Cache tests OK" << std::endl;
}

} // namespace

TME_TEST_MAIN(BrushSettingsTests) {
  try {
    testPNGIconCacheLoading();
    std::cout << "All BrushSettings GPU tests passed successfully!"
              << std::endl;
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "Test suite failed: " << ex.what() << std::endl;
    return 1;
  }
}
