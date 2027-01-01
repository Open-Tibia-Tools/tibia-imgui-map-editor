#include "Core/TextureHandle.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuTexture.h"
#include "Tests/GpuTestContext.h"
#include "UI/Core/ImGuiContextData.h"
#include "UI/Utils/ImGuiTexture.h"
#include "Tests/TestEntry.h"

#include <SDL3/SDL.h>
#include <array>
#include <cstdint>
#include <imgui.h>
#include <imgui_impl_sdlgpu3.h>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Rendering;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

std::array<uint8_t, 4> sampleRgba(const std::vector<uint8_t> &rgba, uint32_t w,
                                  uint32_t h, uint32_t x, uint32_t y) {
  require(x < w && y < h, "sampleRgba coordinates out of bounds");
  const size_t idx = (static_cast<size_t>(y) * w + x) * 4u;
  return {rgba[idx + 0], rgba[idx + 1], rgba[idx + 2], rgba[idx + 3]};
}

bool isExactColor(const std::array<uint8_t, 4> &px, uint8_t r, uint8_t g,
                  uint8_t b, uint8_t a) {
  return px[0] == r && px[1] == g && px[2] == b && px[3] == a;
}

std::vector<uint8_t> makeCheckerboardRgba(uint32_t size) {
  std::vector<uint8_t> pixels(static_cast<size_t>(size) * size * 4u);
  for (uint32_t y = 0; y < size; ++y) {
    for (uint32_t x = 0; x < size; ++x) {
      const size_t idx = (static_cast<size_t>(y) * size + x) * 4u;
      const bool red = ((x + y) % 2u) == 0u;
      pixels[idx + 0] = red ? 255u : 0u;
      pixels[idx + 1] = 0u;
      pixels[idx + 2] = red ? 0u : 255u;
      pixels[idx + 3] = 255u;
    }
  }
  return pixels;
}

void renderImGuiFrameToTarget(SDL_GPUDevice *raw_dev, GpuRenderTarget &target) {
  ImGui::Render();
  SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(raw_dev);
  require(cmd != nullptr, "SDL_AcquireGPUCommandBuffer failed");

  ImGui_ImplSDLGPU3_PrepareDrawData(ImGui::GetDrawData(), cmd);

  const SDL_GPUColorTargetInfo color_target =
      target.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
  SDL_GPURenderPass *pass =
      SDL_BeginGPURenderPass(cmd, &color_target, 1u, nullptr);
  require(pass != nullptr, "SDL_BeginGPURenderPass failed");

  ImGui_ImplSDLGPU3_RenderDrawData(ImGui::GetDrawData(), cmd, pass);
  SDL_EndGPURenderPass(pass);

  require(SDL_SubmitGPUCommandBuffer(cmd),
          "SDL_SubmitGPUCommandBuffer failed");
}

void verifyStrictCheckerboard(const std::vector<uint8_t> &rgba,
                              uint32_t target_size, uint32_t tex_size,
                              const char *label) {
  const uint32_t cell_size = target_size / tex_size;
  require(cell_size * tex_size == target_size,
          "target_size must be an integer multiple of tex_size");

  for (uint32_t y = 0; y < target_size; ++y) {
    for (uint32_t x = 0; x < target_size; ++x) {
      const auto px = sampleRgba(rgba, target_size, target_size, x, y);
      const bool expect_red = (((x / cell_size) + (y / cell_size)) % 2u) == 0u;
      const bool ok = expect_red ? isExactColor(px, 255, 0, 0, 255)
                                 : isExactColor(px, 0, 0, 255, 255);
      if (!ok) {
        throw std::runtime_error(
            std::string(label) + ": non-nearest pixel at (" +
            std::to_string(x) + "," + std::to_string(y) + ") = (" +
            std::to_string(px[0]) + "," + std::to_string(px[1]) + "," +
            std::to_string(px[2]) + "," + std::to_string(px[3]) + ")");
      }
    }
  }
}

} // namespace

TME_TEST_MAIN(ImGuiNearestSamplerTests) {
  try {
    constexpr uint32_t kTexSize = 4u;
    constexpr uint32_t kTargetSize = 64u;

    TestSupport::GpuTestContext ctx(true);
    SDL_GPUDevice *raw_dev = ctx.device().handle();

    GpuTexture tex;
    require(tex.create2D(raw_dev, kTexSize, kTexSize,
                         SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                         SDL_GPU_TEXTUREUSAGE_SAMPLER),
            "GpuTexture::create2D failed");
    const std::vector<uint8_t> checker = makeCheckerboardRgba(kTexSize);
    require(ctx.device().uploadTextureImmediate(tex.handle(), checker.data(),
                                                kTexSize, kTexSize, 4u),
            "uploadTextureImmediate failed");

    GpuRenderTarget target(raw_dev);
    require(target.resize(static_cast<int>(kTargetSize),
                          static_cast<int>(kTargetSize)),
            "GpuRenderTarget::resize failed");

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    UI::ImGuiContextData ctx_data{};
    require(UI::attachImGuiContextData(&ctx_data),
            "attachImGuiContextData failed");
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(static_cast<float>(kTargetSize),
                            static_cast<float>(kTargetSize));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    io.DeltaTime = 1.0f / 60.0f;

    ImGui_ImplSDLGPU3_InitInfo init_info{};
    init_info.Device = raw_dev;
    init_info.ColorTargetFormat = GpuRenderTarget::FORMAT;
    init_info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
    require(ImGui_ImplSDLGPU3_Init(&init_info),
            "ImGui_ImplSDLGPU3_Init failed");

    ImGuiPlatformIO &platform_io = ImGui::GetPlatformIO();
    UI::SetSamplerCallbacks(UI::SamplerCallbacks{
        .set_nearest = platform_io.DrawCallback_SetSamplerNearest,
        .reset_render_state = platform_io.DrawCallback_ResetRenderState,
    });
    require(UI::GetSamplerCallbacks().set_nearest ==
                platform_io.DrawCallback_SetSamplerNearest,
            "GetSamplerCallbacks must return per-context nearest callback");

    const Core::TextureHandle tex_handle =
        Core::TextureHandle::fromPtr(tex.handle());
    const ImVec2 full_size(static_cast<float>(kTargetSize),
                           static_cast<float>(kTargetSize));

    // Pass 1: UI::imageNearest must produce exact checkerboard with zero blending.
    ImGui_ImplSDLGPU3_NewFrame();
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(full_size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("NearestTest", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoBackground);
    UI::imageNearest(tex_handle, full_size);
    ImGui::End();
    ImGui::PopStyleVar(3);

    renderImGuiFrameToTarget(raw_dev, target);

    std::vector<uint8_t> rgba_nearest;
    require(GpuReadback::downloadTextureRgba(ctx.device(), target.texture(),
                                             kTargetSize, kTargetSize,
                                             rgba_nearest),
            "GpuReadback failed for UI::imageNearest");
    verifyStrictCheckerboard(rgba_nearest, kTargetSize, kTexSize,
                             "UI::imageNearest");

    // Pass 2: UI::addImageNearest must also produce zero bilinear blending.
    ImGui_ImplSDLGPU3_NewFrame();
    ImGui::NewFrame();
    UI::addImageNearest(ImGui::GetBackgroundDrawList(), tex_handle,
                        ImVec2(0.0f, 0.0f), full_size);
    renderImGuiFrameToTarget(raw_dev, target);

    std::vector<uint8_t> rgba_add_nearest;
    require(GpuReadback::downloadTextureRgba(ctx.device(), target.texture(),
                                             kTargetSize, kTargetSize,
                                             rgba_add_nearest),
            "GpuReadback failed for UI::addImageNearest");
    verifyStrictCheckerboard(rgba_add_nearest, kTargetSize, kTexSize,
                             "UI::addImageNearest");

    // Pass 3 (negative control): default ImGui::Image uses linear filtering and
    // must blend across texel boundaries.
    ImGui_ImplSDLGPU3_NewFrame();
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(full_size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("LinearControlTest", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoBackground);
    ImGui::Image(UI::toImTextureId(tex_handle), full_size);
    ImGui::End();
    ImGui::PopStyleVar(3);

    renderImGuiFrameToTarget(raw_dev, target);

    std::vector<uint8_t> rgba_linear;
    require(GpuReadback::downloadTextureRgba(ctx.device(), target.texture(),
                                             kTargetSize, kTargetSize,
                                             rgba_linear),
            "GpuReadback failed for linear control");
    const auto edge_px = sampleRgba(rgba_linear, kTargetSize, kTargetSize, 15u, 8u);
    require(edge_px[0] > 0u && edge_px[2] > 0u,
            "Linear control expected blended R/B channels at texel boundary");

    UI::SetSamplerCallbacks({});
    ImGui_ImplSDLGPU3_Shutdown();
    (void)UI::detachImGuiContextData(&ctx_data);
    ImGui::DestroyContext();
    target.reset();
    tex.reset();

    ctx.assertNoValidationErrors();
    std::cout << "ALL ImGuiNearestSamplerTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TEST FAILED: " << e.what() << "\n";
    return 1;
  }
}
