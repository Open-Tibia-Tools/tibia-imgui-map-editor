#pragma once

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "IO/ISpriteSource.h"
#include "Services/Map/Fill/BucketRegionCollector.h"
#include <imgui.h>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace BucketFillTestHelpers {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;

inline void check(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

inline std::unique_ptr<Item> makeOwned(BrushRegistry &reg, const IBrush &b,
                                       uint16_t id) {
  auto item = std::make_unique<Item>(id);
  item->setOwnerBrushId(reg.getBrushId(&b));
  return item;
}

inline void buildWalledRoom(ChunkedMap &map, BrushRegistry &reg,
                            WallBrush &wall, uint16_t groundId, int32_t x0,
                            int32_t y0, int32_t x1, int32_t y1, int16_t z = 7) {
  for (int32_t y = y0; y <= y1; ++y) {
    for (int32_t x = x0; x <= x1; ++x) {
      auto *t = map.getOrCreateTile({x, y, z});
      t->emplaceGround(groundId, nullptr);
      const bool border = (x == x0 || x == x1 || y == y0 || y == y1);
      if (border) {
        t->addItemDirect(makeOwned(reg, wall, wall.getPreviewItemId()));
      }
    }
  }
}

inline void registerBasicWall(WallBrush &wb) {
  wb.addWallItem(WallAlign::Pole, 1000, 10);
  wb.addWallItem(WallAlign::Horizontal, 1001, 10);
  wb.addWallItem(WallAlign::Vertical, 1002, 10);
  wb.addWallItem(WallAlign::NorthwestDiagonal, 1003, 10);
  wb.addWallItem(WallAlign::NortheastDiagonal, 1004, 10);
  wb.addWallItem(WallAlign::SouthwestDiagonal, 1005, 10);
  wb.addWallItem(WallAlign::SoutheastDiagonal, 1006, 10);
}

struct DummyCamera final : Domain::ICoordinateTransformer {
  Domain::Position screenToTile(const glm::vec2 &p) const override {
    return {static_cast<int32_t>(p.x), static_cast<int32_t>(p.y), 7};
  }
  glm::vec2 tileToScreen(const Domain::Position &p) const override {
    return {static_cast<float>(p.x), static_cast<float>(p.y)};
  }
  glm::vec2 getViewportPos() const override { return {0.0f, 0.0f}; }
  glm::vec2 getViewportSize() const override { return {100.0f, 100.0f}; }
  glm::vec2 getCameraPosition() const override { return {0.0f, 0.0f}; }
  float getZoom() const override { return 1.0f; }
  int getCurrentFloor() const override { return 7; }
};

struct ScopedHeadlessImGui {
  ImGuiContext *prev = nullptr;
  ImGuiContext *ctx = nullptr;
  ScopedHeadlessImGui() {
    prev = ImGui::GetCurrentContext();
    ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800.0f, 600.0f);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char *pixels = nullptr;
    int w = 0;
    int h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    io.Fonts->SetTexID(static_cast<ImTextureID>(1));
  }
  ~ScopedHeadlessImGui() {
    ImGui::DestroyContext(ctx);
    ImGui::SetCurrentContext(prev);
  }
};

struct FakeDimSpriteSource final : IO::ISpriteSource {
  uint32_t sprite_count = 1u;
  uint16_t dim = 32u;
  explicit FakeDimSpriteSource(uint32_t count = 1u, uint16_t d = 32u)
      : sprite_count(count), dim(d) {}
  uint32_t getSpriteCount() const override { return sprite_count; }
  uint32_t getSignature() const override { return 1u; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t) const override {
    return {dim, dim};
  }
  std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t) override {
    return std::nullopt;
  }
};

} // namespace BucketFillTestHelpers
