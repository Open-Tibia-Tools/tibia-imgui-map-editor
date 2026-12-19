#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/GamePreviewState.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmReader.h"
#include "Rendering/Core/Framebuffer.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Services/ClientDataService.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace WallOcclusionTest {

namespace fs = std::filesystem;
using namespace MapEditor;

struct TempDirGuard {
  fs::path path;
  explicit TempDirGuard(const char *name)
      : path(fs::temp_directory_path() / name) {
    std::error_code ec;
    fs::remove_all(path, ec);
    fs::create_directories(path);
  }
  ~TempDirGuard() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

inline bool nearColorPx(const std::vector<uint8_t> &rgba, int w, int h, int px,
                        int py, uint8_t r, uint8_t g, uint8_t b, int tol = 12) {
  if (px < 0 || py < 0 || px >= w || py >= h) {
    return false;
  }
  const int gl_y = h - 1 - py;
  const size_t idx = (static_cast<size_t>(gl_y) * w + px) * 4u;
  return std::abs(int(rgba[idx + 0]) - int(r)) <= tol &&
         std::abs(int(rgba[idx + 1]) - int(g)) <= tol &&
         std::abs(int(rgba[idx + 2]) - int(b)) <= tol;
}

template <typename RenderFn, typename RequireFn>
inline void runGroundlessRailingsOtbmTest(const Services::ClientDataService &cd,
                                          Rendering::Framebuffer &fbo,
                                          RenderFn &&renderPreview,
                                          RequireFn &&require) {
  TempDirGuard tmp("tme-wall-occlusion-otbm");
  const fs::path otbmPath = tmp.path / "groundless_railings.otbm";

  // Build real OTBM V2 with two scenes:
  // Scene A around (100,100): ground everywhere except groundless 1571 at (99..101, 101)
  // Scene B around (130,100): ground everywhere except groundless 1573 at (131, 99..100)
  auto isGroundless1571 = [](int x, int y) {
    return y == 101 && x >= 99 && x <= 101;
  };
  auto isGroundless1573 = [](int x, int y) {
    return x == 131 && y >= 99 && y <= 100;
  };
  {
    IO::NodeFileWriteHandle w(otbmPath, "OTBM");
    require(w.isOk(), "Failed to create wall occlusion OTBM");
    w.startNode(static_cast<uint8_t>(IO::OtbmNode::RootHeader));
    w.writeU32(static_cast<uint32_t>(IO::OtbmVersion::V2));
    w.writeU16(256);
    w.writeU16(256);
    w.writeU32(3);
    w.writeU32(57);
    w.startNode(static_cast<uint8_t>(IO::OtbmNode::MapData));
    w.startNode(static_cast<uint8_t>(IO::OtbmNode::TileArea));
    w.writeU16(0);
    w.writeU16(0);
    w.writeU8(7);

    auto writeScene = [&](int cx, int cy) {
      for (int y = cy - 8; y <= cy + 8; ++y) {
        for (int x = cx - 8; x <= cx + 8; ++x) {
          w.startNode(static_cast<uint8_t>(IO::OtbmNode::Tile));
          w.writeU8(static_cast<uint8_t>(x));
          w.writeU8(static_cast<uint8_t>(y));
          if (isGroundless1571(x, y)) {
            w.startNode(static_cast<uint8_t>(IO::OtbmNode::Item));
            w.writeU16(1571);
            w.endNode();
          } else if (isGroundless1573(x, y)) {
            w.startNode(static_cast<uint8_t>(IO::OtbmNode::Item));
            w.writeU16(1573);
            w.endNode();
          } else {
            w.writeU8(static_cast<uint8_t>(IO::OtbmAttribute::Item));
            w.writeU16(100);
          }
          w.endNode();
        }
      }
    };
    writeScene(100, 100);
    writeScene(130, 100);

    w.endNode(); // TileArea
    w.endNode(); // MapData
    w.endNode(); // RootHeader
    w.close();
    require(w.isOk(), "Failed to finalize wall occlusion OTBM");
  }

  const auto res = IO::OtbmReader::read(otbmPath, &cd.getItemDefinitionStore());
  require(res.success && res.map != nullptr,
          "OtbmReader::read failed for groundless railings: " + res.error);
  const Domain::ChunkedMap &map = *res.map;

  for (int x = 99; x <= 101; ++x) {
    const auto *t = map.getTile(x, 101, 7);
    require(t && !t->hasGround() && t->getItemCount() == 1 &&
                t->getItem(0)->getServerId() == 1571,
            "Loaded 1571 tile must stay in items_ with !hasGround()");
  }
  for (int y = 99; y <= 100; ++y) {
    const auto *t = map.getTile(131, y, 7);
    require(t && !t->hasGround() && t->getItemCount() == 1 &&
                t->getItem(0)->getServerId() == 1573,
            "Loaded 1573 tile must stay in items_ with !hasGround()");
  }

  auto makeState = [](int px, int py, float ox) {
    Domain::GamePreviewState st;
    st.viewport = {15, 11, Domain::ViewportAspectMode::Classic};
    st.floor_fade = {Domain::FloorViewMode::Normal, 0, 50};
    st.lighting_enabled = false;
    st.control_mode = Domain::PreviewControlMode::PlayerWalk;
    st.player.spawned = true;
    st.player.outfit.lookType = 128;
    st.player.outfit.lookMount = 901;
    st.player.direction = 1;
    st.player.pos = {px, py, 7};
    st.player.walking = true;
    st.player.walk_offset_x = ox;
    return st;
  };

  auto checkZeroClip = [&](const std::vector<uint8_t> &px, int x0, int y0,
                           int x1, int y1, uint8_t occR, uint8_t occG,
                           uint8_t occB, const std::string &label) {
    int occ = 0;
    int clip = 0;
    const int w = fbo.getWidth();
    const int h = fbo.getHeight();
    for (int y = y0; y <= y1; ++y) {
      for (int x = x0; x <= x1; ++x) {
        if (nearColorPx(px, w, h, x, y, occR, occG, occB)) {
          ++occ;
        } else if (nearColorPx(px, w, h, x, y, 30, 80, 240) ||
                   nearColorPx(px, w, h, x, y, 30, 220, 220)) {
          ++clip;
        }
      }
    }
    require(occ > 0 && clip == 0,
            label + " clipping detected: occluder_px=" + std::to_string(occ) +
                " clip_px=" + std::to_string(clip));
  };

  // Note: readFbo() returns the UNCROPPED FBO where (cx, cy) is player.pos's top-left corner,
  // mount (offset 0,0) spans [cx-32+ox, cx+32+ox) x [cy-32, cy+32), and tiles draw at fixed grid offsets.
  // Horizontal groundless 1571 at (99..101, 101) covers [cx-64, cx+64) x [cy, cy+64) for pos=(100,100).
  for (float ox : {-21.0f, -6.0f, 14.0f, 9.5f}) {
    auto [crop, rgba] = renderPreview(map, makeState(100, 100, ox));
    const int cx = crop.virtual_center_x * 32;
    const int cy = crop.virtual_center_y * 32;
    const int x0 = cx - 32 + static_cast<int>(std::ceil(ox)) + 1;
    const int x1 = cx + 32 + static_cast<int>(std::floor(ox)) - 2;
    checkZeroClip(rgba, x0, cy + 2, x1, cy + 30, 240, 40, 40,
                  "OTBM groundless 1571 ox=" + std::to_string(ox));
  }

  // Vertical groundless 1573 at (131, 99..100): player walks along x=130 next to it.
  // WalkE (-21, -6): pos=(130,100), walking_tile=(130,100); 1573 spans [cx, cx+64) x [cy-64, cy+32).
  for (float ox : {-21.0f, -6.0f}) {
    auto [crop, rgba] = renderPreview(map, makeState(130, 100, ox));
    const int cx = crop.virtual_center_x * 32;
    const int cy = crop.virtual_center_y * 32;
    const int x1 = cx + 32 + static_cast<int>(std::floor(ox)) - 1;
    checkZeroClip(rgba, cx + 1, cy - 30, x1, cy + 30, 40, 220, 60,
                  "OTBM groundless 1573 WalkE ox=" + std::to_string(ox));
  }
  // WalkW (+14, +9.5): moving (130,100)->(129,100), pos=(129,100), walking_tile=(130,100);
  // 1573 spans [cx+32, cx+96) x [cy-64, cy+32), overlapping mount up to cx+32+floor(ox)-1.
  for (float ox : {14.0f, 9.5f}) {
    auto [crop, rgba] = renderPreview(map, makeState(129, 100, ox));
    const int cx = crop.virtual_center_x * 32;
    const int cy = crop.virtual_center_y * 32;
    const int x1 = cx + 32 + static_cast<int>(std::floor(ox)) - 1;
    checkZeroClip(rgba, cx + 33, cy - 30, x1, cy + 30, 40, 220, 60,
                  "OTBM groundless 1573 WalkW ox=" + std::to_string(ox));
  }

  std::cout << "[PASS] Real OTBM groundless 1571/1573 occlusion (WalkE -21/-6, WalkW +14/+9.5, 0 clips)\n";
}

} // namespace WallOcclusionTest
