#include "Presentation/Overlays/TileFlagOverlay.h"

#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ICoordinateTransformer.h"
#include "Services/Zones/TileFlagColors.h"
#include "UI/Core/Typography.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace MapEditor::Rendering {
namespace {

inline ImU32 toImU32(const Services::Zones::FlagRgba &c) noexcept {
  return IM_COL32(c.r, c.g, c.b, c.a);
}

void drawMaskWash(ImDrawList *dl, ImVec2 tl, ImVec2 br, uint8_t mask) {
  std::array<ImU32, 4> cols{};
  size_t count = 0;
  for (const auto &def : Services::Zones::kPlayableFlagVisuals) {
    if ((mask & def.maskBit) != 0 && count < cols.size()) {
      cols[count++] = toImU32(def.wash);
    }
  }
  if (count == 0) {
    return;
  }
  if (count == 1) {
    dl->AddRectFilled(tl, br, cols[0]);
    return;
  }
  const ImVec2 tr(br.x, tl.y);
  const ImVec2 bl(tl.x, br.y);
  const ImVec2 c((tl.x + br.x) * 0.5f, (tl.y + br.y) * 0.5f);
  if (count == 2) {
    dl->AddTriangleFilled(tl, tr, bl, cols[0]);
    dl->AddTriangleFilled(tr, br, bl, cols[1]);
  } else if (count == 3) {
    dl->AddTriangleFilled(tl, tr, bl, cols[0]);
    dl->AddTriangleFilled(tr, br, c, cols[1]);
    dl->AddTriangleFilled(br, bl, c, cols[2]);
  } else {
    dl->AddTriangleFilled(tl, tr, c, cols[0]);
    dl->AddTriangleFilled(tr, br, c, cols[1]);
    dl->AddTriangleFilled(br, bl, c, cols[2]);
    dl->AddTriangleFilled(bl, tl, c, cols[3]);
  }
}

} // namespace

void TileFlagOverlay::drawTileFlagsWash(ImDrawList *draw_list, ImVec2 tl,
                                        ImVec2 br, Domain::TileFlag flags) {
  if (!draw_list) {
    return;
  }
  const uint8_t mask = Services::Zones::toPlayableFlagMask(flags);
  if (mask != 0) {
    drawMaskWash(draw_list, tl, br, mask);
  }
}

void TileFlagOverlay::render(ImDrawList *draw_list,
                             const Domain::ICoordinateTransformer &camera,
                             const Domain::ChunkedMap *map, int16_t floor,
                             bool show_special_tiles, bool show_zone_borders,
                             bool always_show_zones) {
  if (!draw_list || !show_special_tiles || !map) {
    return;
  }
  const float zoom = camera.getZoom();
  if (zoom < 0.1f) {
    return;
  }

  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  const Domain::Position tl_pos = camera.screenToTile(vp_pos);
  const Domain::Position br_pos = camera.screenToTile(vp_pos + vp_size);

  const int32_t start_x = std::max<int32_t>(0, std::min(tl_pos.x, br_pos.x) - 1);
  const int32_t end_x = std::min<int32_t>(65535, std::max(tl_pos.x, br_pos.x) + 1);
  const int32_t start_y = std::max<int32_t>(0, std::min(tl_pos.y, br_pos.y) - 1);
  const int32_t end_y = std::min<int32_t>(65535, std::max(tl_pos.y, br_pos.y) + 1);
  const int32_t grid_w = end_x - start_x + 1;
  const int32_t grid_h = end_y - start_y + 1;
  if (grid_w <= 0 || grid_h <= 0) {
    return;
  }

  const size_t total_cells = static_cast<size_t>(grid_w) * grid_h;
  if (mask_grid_.size() < total_cells) {
    mask_grid_.resize(total_cells);
  }
  std::fill_n(mask_grid_.data(), total_cells, static_cast<uint8_t>(0));
  visible_tiles_.clear();

  chunk_buffer_.clear();
  map->getVisibleChunks(start_x, start_y, end_x, end_y, floor, chunk_buffer_);

  for (const Domain::Chunk *chunk : chunk_buffer_) {
    if (!chunk) {
      continue;
    }
    const int32_t cx0 = std::max(start_x, chunk->world_x);
    const int32_t cx1 = std::min(end_x, chunk->world_x + 31);
    const int32_t cy0 = std::max(start_y, chunk->world_y);
    const int32_t cy1 = std::min(end_y, chunk->world_y + 31);
    for (int32_t wy = cy0; wy <= cy1; ++wy) {
      const int ly = wy - chunk->world_y;
      const size_t row_off = static_cast<size_t>(wy - start_y) * grid_w;
      for (int32_t wx = cx0; wx <= cx1; ++wx) {
        const Domain::Tile *tile = chunk->getTile(wx - chunk->world_x, ly);
        if (!tile || (!always_show_zones && !tile->hasGround())) {
          continue;
        }
        const uint8_t mask =
            Services::Zones::toPlayableFlagMask(tile->getFlags());
        if (mask != 0) {
          mask_grid_[row_off + (wx - start_x)] = mask;
          visible_tiles_.push_back({wx, wy, mask});
        }
      }
    }
  }

  if (visible_tiles_.empty()) {
    return;
  }

  const float tile_px = Config::Rendering::TILE_SIZE * zoom;
  const ImU32 outer_col = toImU32(Services::Zones::kZoneBorderOuter);
  const ImU32 inner_col = toImU32(Services::Zones::kZoneBorderInner);

  // Pass 1: diagonal multi-flag washes.
  for (const auto &vt : visible_tiles_) {
    const glm::vec2 s = camera.tileToScreen({vt.x, vt.y, floor});
    drawMaskWash(draw_list, ImVec2(s.x, s.y), ImVec2(s.x + tile_px, s.y + tile_px),
                 vt.mask);
  }

  // Pass 2: connected outer 2px dark + 1px inner white borders.
  if (show_zone_borders && tile_px >= 6.0f) {
    auto hasSameMaskAt = [&](int32_t wx, int32_t wy, uint8_t mask) -> bool {
      if (wx < start_x || wx > end_x || wy < start_y || wy > end_y) {
        return false;
      }
      return mask_grid_[static_cast<size_t>(wy - start_y) * grid_w +
                        (wx - start_x)] == mask;
    };
    const float outer_w = std::max(1.0f, std::min(2.0f, tile_px * 0.12f));
    const float inner_off = outer_w + 0.5f;
    const bool draw_inner = tile_px >= 10.0f;

    for (const auto &vt : visible_tiles_) {
      const bool bN = !hasSameMaskAt(vt.x, vt.y - 1, vt.mask);
      const bool bS = !hasSameMaskAt(vt.x, vt.y + 1, vt.mask);
      const bool bW = !hasSameMaskAt(vt.x - 1, vt.y, vt.mask);
      const bool bE = !hasSameMaskAt(vt.x + 1, vt.y, vt.mask);
      if (!bN && !bS && !bW && !bE) {
        continue;
      }
      const glm::vec2 s = camera.tileToScreen({vt.x, vt.y, floor});
      const float x0 = s.x;
      const float y0 = s.y;
      const float x1 = s.x + tile_px;
      const float y1 = s.y + tile_px;
      if (bN) {
        draw_list->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y0 + outer_w),
                                 outer_col);
        if (draw_inner) {
          draw_list->AddLine(ImVec2(x0 + (bW ? inner_off : 0.0f), y0 + inner_off),
                             ImVec2(x1 - (bE ? inner_off : 0.0f), y0 + inner_off),
                             inner_col, 1.0f);
        }
      }
      if (bS) {
        draw_list->AddRectFilled(ImVec2(x0, y1 - outer_w), ImVec2(x1, y1),
                                 outer_col);
        if (draw_inner) {
          draw_list->AddLine(ImVec2(x0 + (bW ? inner_off : 0.0f), y1 - inner_off),
                             ImVec2(x1 - (bE ? inner_off : 0.0f), y1 - inner_off),
                             inner_col, 1.0f);
        }
      }
      if (bW) {
        draw_list->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + outer_w, y1),
                                 outer_col);
        if (draw_inner) {
          draw_list->AddLine(ImVec2(x0 + inner_off, y0 + (bN ? inner_off : 0.0f)),
                             ImVec2(x0 + inner_off, y1 - (bS ? inner_off : 0.0f)),
                             inner_col, 1.0f);
        }
      }
      if (bE) {
        draw_list->AddRectFilled(ImVec2(x1 - outer_w, y0), ImVec2(x1, y1),
                                 outer_col);
        if (draw_inner) {
          draw_list->AddLine(ImVec2(x1 - inner_off, y0 + (bN ? inner_off : 0.0f)),
                             ImVec2(x1 - inner_off, y1 - (bS ? inner_off : 0.0f)),
                             inner_col, 1.0f);
        }
      }
    }
  }

  // Pass 3: Pole-of-Inaccessibility cluster badges.
  if (tile_px >= 12.0f) {
    const Services::Zones::FlagClusterBounds bounds{start_x, start_y, end_x,
                                                    end_y};
    const auto &badges =
        cluster_finder_.findClusters(floor, bounds, visible_tiles_);
    UI::Typography::ScopedFont badge_font(UI::Typography::Role::Small);
    for (const auto &badge : badges) {
      const Services::Zones::FlagVisualDef *def =
          Services::Zones::findFlagVisualByMaskBit(badge.mask_bit);
      if (!def) {
        continue;
      }
      const glm::vec2 s =
          camera.tileToScreen({badge.center_x, badge.center_y, floor});
      const ImVec2 ts = ImGui::CalcTextSize(def->label);
      const float w = std::max(badge.width, ts.x + 14.0f);
      const float h = std::max(badge.height, ts.y + 8.0f);
      const float cx = s.x + tile_px * 0.5f + badge.offset_x;
      const float cy = s.y + tile_px * 0.5f + badge.offset_y;
      const ImVec2 pmin(std::floor(cx - w * 0.5f), std::floor(cy - h * 0.5f));
      const ImVec2 pmax(pmin.x + w, pmin.y + h);

      const uint8_t bg_r = static_cast<uint8_t>(15 * 0.82f + def->wash.r * 0.18f);
      const uint8_t bg_g = static_cast<uint8_t>(15 * 0.82f + def->wash.g * 0.18f);
      const uint8_t bg_b = static_cast<uint8_t>(23 * 0.82f + def->wash.b * 0.18f);
      const ImU32 fg = IM_COL32(def->wash.r, def->wash.g, def->wash.b, 250);
      const ImU32 bg = IM_COL32(bg_r, bg_g, bg_b, 242);
      const ImU32 shadow = IM_COL32(5, 5, 8, 205);

      draw_list->AddRectFilled(ImVec2(pmin.x + 1.0f, pmin.y + 1.0f),
                               ImVec2(pmax.x + 1.0f, pmax.y + 1.0f), shadow,
                               3.0f);
      draw_list->AddRectFilled(pmin, pmax, bg, 3.0f);
      draw_list->AddRect(pmin, pmax, fg, 3.0f, 0, 1.0f);
      draw_list->AddText(ImVec2(std::floor(cx - ts.x * 0.5f),
                                std::floor(cy - ts.y * 0.5f)),
                         fg, def->label);
    }
  }
}

} // namespace MapEditor::Rendering
