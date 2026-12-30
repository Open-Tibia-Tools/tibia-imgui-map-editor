#pragma once

#include "Tests/GpuOffscreenContext.h"
#include "Tests/OffscreenImGuiHarness.h"

#include "Domain/ChunkedMap.h"
#include "Domain/OtbmVersion.h"
#include "Presentation/StatusBar.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Utils/PathUtf8.h"

#include <cstdint>
#include <filesystem>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace SystemFeedbackVisual {

inline constexpr int kShotWidth = 1280;
inline constexpr int kShotHeight = 720;
inline constexpr int kWarmupFrames = 3;

inline void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

inline void assertHasVisualVariance(const std::vector<uint8_t> &rgba,
                                    std::string_view label) {
  require(rgba.size() >= 16u, std::string(label) + ": empty capture buffer");
  size_t distinct = 0u;
  const uint8_t r0 = rgba[0], g0 = rgba[1], b0 = rgba[2];
  for (size_t i = 0; i + 3u < rgba.size(); i += 4u) {
    if (rgba[i] != r0 || rgba[i + 1u] != g0 || rgba[i + 2u] != b0) {
      ++distinct;
      if (distinct > 500u) return;
    }
  }
  throw std::runtime_error(std::string(label) +
                           ": rendered screenshot appears blank/uniform");
}

struct CaptureEnv {
  VisualProof::GpuOffscreenContext &gpu;
  VisualProof::ScopedImGuiSdl &imgui;
  MapEditor::Rendering::GpuFrameContext &frame_ctx;
  MapEditor::Rendering::GpuRenderTarget &target;
  std::filesystem::path out_dir;

  void save(std::string_view filename, const std::vector<uint8_t> &rgba) const {
    assertHasVisualVariance(rgba, filename);
    const std::filesystem::path dst =
        out_dir / MapEditor::Utils::toUtf8Path(filename);
    VisualProof::saveTopDownPng(dst, rgba, target.getWidth(),
                                target.getHeight());
    std::cout << "[CAPTURED] " << filename << " (" << target.getWidth() << "x"
              << target.getHeight() << ")\n";
  }
};

inline void renderMockEditorShell(
    const MapEditor::Presentation::StatusBarContext &bar_ctx,
    MapEditor::Presentation::StatusBar &status_bar,
    MapEditor::Presentation::StatusBarResult &out_bar_res,
    ImRect &out_bar_rect,
    ImRect &out_dock_rect) {
  out_bar_res = status_bar.render(bar_ctx);
  if (ImGuiWindow *bar_win = ImGui::FindWindowByName(
          MapEditor::Presentation::StatusBar::kWindowName)) {
    out_bar_rect = bar_win->Rect();
  }

  ImGuiViewport *vp = ImGui::GetMainViewport();
  out_dock_rect = ImRect(vp->WorkPos, ImVec2(vp->WorkPos.x + vp->WorkSize.x,
                                             vp->WorkPos.y + vp->WorkSize.y));
  (void)ImGui::DockSpaceOverViewport(
      0, vp, ImGuiDockNodeFlags_PassthruCentralNode);
}

inline std::unique_ptr<MapEditor::Domain::ChunkedMap>
makeVisualMockMap(const std::string &name) {
  auto map = std::make_unique<MapEditor::Domain::ChunkedMap>();
  map->createNew(
      64, 64, 1525,
      MapEditor::Domain::toRawOtbmVersion(MapEditor::Domain::OtbmVersion::V4),
      3, 60);
  map->setName(name);
  return map;
}

void runCoreScenarios(CaptureEnv &env);
void runImportScenarios(CaptureEnv &env);
void runPolishScenarios(CaptureEnv &env);

} // namespace SystemFeedbackVisual
