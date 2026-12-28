#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/PreviewTypes.h"
#include "Services/Selection/SelectionPreviewTypes.h"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <initializer_list>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace MapEditor::TestSupport {

inline void require(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
  }
}

[[nodiscard]] inline Domain::ItemDefinition
makeDef(uint16_t sid, Domain::ItemGroup group, std::vector<uint32_t> sids,
        uint8_t w = 1, uint8_t h = 1, uint8_t frames = 1) {
  Domain::ItemDefinition d;
  d.server_id = d.client_id = sid;
  d.group = group;
  d.width = w;
  d.height = h;
  d.frames = frames;
  d.sprite_ids = std::move(sids);
  return d;
}

[[nodiscard]] inline Domain::ItemDefinition
makeSimpleDef(uint16_t sid, Domain::ItemGroup group, uint32_t sprite_id,
              bool on_bottom_order1 = false) {
  Domain::ItemDefinition d;
  d.server_id = d.client_id = sid;
  d.group = group;
  d.sprite_ids = {sprite_id};
  if (on_bottom_order1) {
    d.flags = Domain::ItemFlag::AlwaysOnBottom;
    d.always_on_top_order = 1;
  }
  return d;
}

[[nodiscard]] inline std::unique_ptr<Domain::Item>
makeItem(const Services::ClientDataService &cd, uint16_t sid) {
  auto it = std::make_unique<Domain::Item>(sid);
  if (const auto *type = cd.getItemTypeByServerId(sid)) {
    it->setType(type);
    it->setClientId(type->client_id);
  }
  return it;
}

[[nodiscard]] inline std::unique_ptr<Domain::Item>
makeTypedItem(uint16_t sid, const Domain::ItemType *type) {
  auto it = std::make_unique<Domain::Item>(sid);
  it->setType(type);
  if (type) {
    it->setClientId(type->client_id);
  }
  return it;
}

inline void addItemToTile(Domain::ChunkedMap &map,
                          const Services::ClientDataService &cd,
                          Domain::Position pos, uint16_t sid,
                          bool as_ground = false) {
  auto *tile = map.getOrCreateTile(pos);
  auto item = makeItem(cd, sid);
  if (as_ground) {
    tile->setGround(std::move(item));
  } else {
    tile->addItemDirect(std::move(item));
  }
}

inline void countMaskBits(const Services::Selection::UnifiedMaskData &m,
                          size_t &vis, size_t &occ) noexcept {
  vis = occ = 0u;
  for (uint8_t b : m.packed_r8) {
    if ((b & Services::Selection::UnifiedMaskData::kBitVisible) != 0u) {
      ++vis;
    } else if ((b & Services::Selection::UnifiedMaskData::kBitOccluded) != 0u) {
      ++occ;
    }
  }
}

[[nodiscard]] inline uint8_t
sampleWorldRel(const Services::Selection::UnifiedMaskData &m, int wx,
               int wy) noexcept {
  if (m.step <= 0 || wx < m.min_x || wy < m.min_y) return 0u;
  const int cx = (wx - m.min_x) / m.step;
  const int cy = (wy - m.min_y) / m.step;
  if (cx < 0 || cx >= m.width || cy < 0 || cy >= m.height) return 0u;
  return m.at(cx, cy);
}

[[nodiscard]] inline Services::Preview::PreviewTileData makePreviewTile(
    int dx, int dy, bool primary_fp,
    std::initializer_list<std::pair<uint32_t, Services::Preview::PreviewItemRole>>
        items,
    bool erase = false, bool closed_outer = false) {
  Services::Preview::PreviewTileData t(dx, dy, 0);
  t.is_primary_footprint = primary_fp;
  t.is_erase_preview = erase;
  t.replace_map_hooks = true;
  t.use_closed_outer_silhouette = closed_outer;
  for (const auto &[id, role] : items) {
    t.addItem(id, 0, 0.0f, std::nullopt, role);
  }
  return t;
}

[[nodiscard]] inline std::vector<uint8_t>
makeSolidRgba(uint16_t w, uint16_t h, uint8_t alpha = 255u) {
  std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4u, 255u);
  for (size_t i = 3; i < rgba.size(); i += 4) {
    rgba[i] = alpha;
  }
  return rgba;
}

[[nodiscard]] inline std::vector<uint8_t>
makeRectRgba(uint16_t w, uint16_t h, int x0, int y0, int x1, int y1) {
  std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4u, 0u);
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      if (x >= 0 && x < w && y >= 0 && y < h) {
        const size_t idx = (static_cast<size_t>(y) * w + x) * 4u;
        rgba[idx + 0] = 255u;
        rgba[idx + 1] = 255u;
        rgba[idx + 2] = 255u;
        rgba[idx + 3] = 255u;
      }
    }
  }
  return rgba;
}

class TestCamera final : public Domain::ICoordinateTransformer {
public:
  explicit TestCamera(int floor = 7, float zoom = 1.0f,
                      glm::vec2 viewport_size = {640.0f, 480.0f},
                      glm::vec2 camera_pos = {0.0f, 0.0f})
      : floor_(floor), zoom_(zoom), viewport_size_(viewport_size),
        camera_pos_(camera_pos) {}

  Domain::Position screenToTile(const glm::vec2 &p) const override {
    const float s = 32.0f * zoom_;
    return {static_cast<int32_t>(std::floor(p.x / s)),
            static_cast<int32_t>(std::floor(p.y / s)),
            static_cast<int16_t>(floor_)};
  }
  glm::vec2 tileToScreen(const Domain::Position &p) const override {
    return {static_cast<float>(p.x) * 32.0f * zoom_,
            static_cast<float>(p.y) * 32.0f * zoom_};
  }
  glm::vec2 getCameraPosition() const override { return camera_pos_; }
  float getZoom() const override { return zoom_; }
  int getCurrentFloor() const override { return floor_; }
  glm::vec2 getViewportPos() const override { return {0.0f, 0.0f}; }
  glm::vec2 getViewportSize() const override { return viewport_size_; }

private:
  int floor_ = 7;
  float zoom_ = 1.0f;
  glm::vec2 viewport_size_{640.0f, 480.0f};
  glm::vec2 camera_pos_{0.0f, 0.0f};
};

} // namespace MapEditor::TestSupport
