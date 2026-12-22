#include "Presentation/Overlays/HouseOverlay.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/HouseMetrics.h"
#include "Domain/ICoordinateTransformer.h"
#include "UI/Core/Typography.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <string_view>

namespace MapEditor::Rendering {
namespace {

constexpr float kMinZoomForHouseLabels = 0.25f;
constexpr float kMinZoomForDetailLine = 0.50f;

std::string sanitizeAsciiLabel(std::string_view raw,
                               std::string_view fallback) {
  std::string out;
  out.reserve(raw.size());
  for (char ch : raw) {
    const unsigned char u = static_cast<unsigned char>(ch);
    if (u >= 32 && u <= 126) {
      out.push_back(ch);
    }
  }
  while (!out.empty() && out.back() == ' ') {
    out.pop_back();
  }
  size_t start = 0;
  while (start < out.size() && out[start] == ' ') {
    ++start;
  }
  if (start > 0) {
    out.erase(0, start);
  }
  return out.empty() ? std::string(fallback) : out;
}

std::string formatUintWithCommas(uint32_t value) {
  const std::string raw = std::to_string(value);
  std::string out;
  out.reserve(raw.size() + raw.size() / 3);
  const size_t len = raw.size();
  for (size_t i = 0; i < len; ++i) {
    if (i > 0 && ((len - i) % 3) == 0) {
      out.push_back(',');
    }
    out.push_back(raw[i]);
  }
  return out;
}

} // namespace

void HouseOverlay::clearCache() noexcept {
  cached_map_ = nullptr;
  cached_revision_ = 0;
  cached_floor_ = -1;
  cached_badges_.clear();
  sorted_houses_scratch_.clear();
  fallback_sqm_.clear();
}

void HouseOverlay::rebuildCache(const Domain::ChunkedMap &map, int16_t floor) {
  cached_map_ = &map;
  cached_revision_ = map.getRevision();
  cached_floor_ = floor;
  cached_badges_.clear();
  sorted_houses_scratch_.clear();
  fallback_sqm_.clear();

  const auto &houses = map.getHouses();
  if (houses.empty()) {
    return;
  }

  sorted_houses_scratch_.reserve(houses.size());
  bool anyEmptyTiles = false;
  for (const auto &[id, housePtr] : houses) {
    (void)id;
    if (!housePtr) {
      continue;
    }
    sorted_houses_scratch_.push_back(housePtr.get());
    if (housePtr->tiles.empty()) {
      anyEmptyTiles = true;
    }
  }
  std::sort(sorted_houses_scratch_.begin(), sorted_houses_scratch_.end(),
            [](const Domain::House *a, const Domain::House *b) {
              return a->id < b->id;
            });

  if (anyEmptyTiles) {
    fallback_sqm_ = Domain::computeFallbackHouseWalkableSizes(map);
  }

  cached_badges_.reserve(sorted_houses_scratch_.size());
  for (const Domain::House *house : sorted_houses_scratch_) {
    const Domain::HouseFloorSummary summary =
        Domain::computeHouseFloorSummary(map, *house, floor);
    if (summary.tile_count == 0) {
      continue;
    }

    const size_t sqm = Domain::computeHouseWalkableSize(
        map, *house, fallback_sqm_.empty() ? nullptr : &fallback_sqm_);
    const std::string cleanName = sanitizeAsciiLabel(house->name, "House");
    const char *tag = house->is_guildhall ? "[GH]" : "House";

    std::string townPart;
    if (house->town_id > 0) {
      if (const auto *town = map.getTown(house->town_id)) {
        const std::string cleanTown = sanitizeAsciiLabel(town->name, "");
        if (!cleanTown.empty()) {
          townPart = " | " + cleanTown;
        }
      }
    }

    CachedHouseBadge badge;
    badge.house_id = house->id;
    badge.summary = summary;
    badge.is_guildhall = house->is_guildhall;
    badge.title_line = std::format("{} {} #{}", tag, cleanName, house->id);
    badge.detail_line = std::format("{} gp | {} sqm{}",
                                    formatUintWithCommas(house->rent), sqm,
                                    townPart);
    cached_badges_.push_back(std::move(badge));
  }
}

void HouseOverlay::render(ImDrawList *draw_list,
                          const Domain::ICoordinateTransformer &camera,
                          const Domain::ChunkedMap *map, int16_t floor,
                          bool show_houses, bool show_as_minimap,
                          uint32_t active_house_id) {
  if (!draw_list || !show_houses || show_as_minimap || !map) {
    return;
  }
  const float zoom = camera.getZoom();
  if (zoom < kMinZoomForHouseLabels) {
    return;
  }
  if (map->getHouses().empty()) {
    return;
  }

  if (cached_map_ != map || cached_revision_ != map->getRevision() ||
      cached_floor_ != floor) {
    rebuildCache(*map, floor);
  }
  if (cached_badges_.empty()) {
    return;
  }

  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  const Domain::Position tl_pos = camera.screenToTile(vp_pos);
  const Domain::Position br_pos = camera.screenToTile(vp_pos + vp_size);

  const int32_t start_x = std::max<int32_t>(0, std::min(tl_pos.x, br_pos.x) - 2);
  const int32_t end_x =
      std::min<int32_t>(65535, std::max(tl_pos.x, br_pos.x) + 2);
  const int32_t start_y = std::max<int32_t>(0, std::min(tl_pos.y, br_pos.y) - 2);
  const int32_t end_y =
      std::min<int32_t>(65535, std::max(tl_pos.y, br_pos.y) + 2);

  const float tile_px = Config::Rendering::TILE_SIZE * zoom;
  const bool show_detail = zoom >= kMinZoomForDetailLine;
  constexpr float pad_x = 7.0f;
  constexpr float pad_y = 4.0f;
  constexpr float line_gap = 2.0f;
  constexpr float rounding = 4.0f;

  UI::Typography::ScopedFont badge_font(UI::Typography::Role::Small);

  for (const CachedHouseBadge &badge : cached_badges_) {
    const auto &s = badge.summary;
    if (s.max_x < start_x || s.min_x > end_x || s.max_y < start_y ||
        s.min_y > end_y) {
      continue;
    }
    if (s.anchor.x < start_x || s.anchor.x > end_x || s.anchor.y < start_y ||
        s.anchor.y > end_y) {
      continue;
    }

    const glm::vec2 screen = camera.tileToScreen(s.anchor);
    const float cx = screen.x + tile_px * 0.5f;
    const float cy = screen.y + tile_px * 0.5f;

    const ImVec2 title_sz = ImGui::CalcTextSize(badge.title_line.c_str());
    const ImVec2 detail_sz =
        show_detail ? ImGui::CalcTextSize(badge.detail_line.c_str())
                    : ImVec2(0.0f, 0.0f);

    const float content_w = std::max(title_sz.x, detail_sz.x);
    const float content_h =
        show_detail ? (title_sz.y + line_gap + detail_sz.y) : title_sz.y;
    const float box_w = content_w + pad_x * 2.0f;
    const float box_h = content_h + pad_y * 2.0f;

    const ImVec2 pmin(std::floor(cx - box_w * 0.5f),
                      std::floor(cy - box_h * 0.5f));
    const ImVec2 pmax(pmin.x + box_w, pmin.y + box_h);

    const bool is_active =
        (active_house_id != 0 && badge.house_id == active_house_id);

    ImU32 bg = IM_COL32(16, 24, 32, 232);
    ImU32 border = IM_COL32(110, 195, 235, 220);
    ImU32 title_col = IM_COL32(234, 244, 250, 255);
    const ImU32 detail_col = IM_COL32(192, 206, 218, 240);
    const ImU32 shadow = IM_COL32(5, 5, 8, 200);
    float border_thick = 1.0f;

    if (is_active) {
      bg = IM_COL32(34, 28, 16, 240);
      border = IM_COL32(255, 200, 75, 255);
      title_col = IM_COL32(255, 236, 170, 255);
      border_thick = 1.5f;
    } else if (badge.is_guildhall) {
      bg = IM_COL32(20, 24, 38, 234);
      border = IM_COL32(150, 175, 255, 230);
      title_col = IM_COL32(226, 236, 255, 255);
    }

    draw_list->AddRectFilled(ImVec2(pmin.x + 1.0f, pmin.y + 1.0f),
                             ImVec2(pmax.x + 1.0f, pmax.y + 1.0f), shadow,
                             rounding);
    draw_list->AddRectFilled(pmin, pmax, bg, rounding);
    draw_list->AddRect(pmin, pmax, border, rounding, 0, border_thick);

    const float title_x = std::floor(cx - title_sz.x * 0.5f);
    const float title_y = pmin.y + pad_y;
    draw_list->AddText(ImVec2(title_x, title_y), title_col,
                       badge.title_line.c_str());

    if (show_detail) {
      const float detail_x = std::floor(cx - detail_sz.x * 0.5f);
      const float detail_y = title_y + title_sz.y + line_gap;
      draw_list->AddText(ImVec2(detail_x, detail_y), detail_col,
                         badge.detail_line.c_str());
    }
  }
}

} // namespace MapEditor::Rendering
