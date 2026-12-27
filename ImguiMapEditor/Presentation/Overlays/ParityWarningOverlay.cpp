#include "Presentation/Overlays/ParityWarningOverlay.h"

#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Position.h"
#include "Services/Map/MapParityTypes.h"
#include "Services/Map/MapParityValidator.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include <algorithm>
#include <cmath>
#include <cfloat>

namespace MapEditor::Presentation {
namespace {

constexpr int32_t kDefaultMaxCoord = 65535;
constexpr size_t kInitialChunkBufferReserve = 512u;

[[nodiscard]] ImU32 toImU32WithAlpha(const ImVec4 &color,
                                     float alpha) noexcept {
  return ImGui::ColorConvertFloat4ToU32(
      ImVec4(color.x, color.y, color.z, std::clamp(alpha, 0.0f, 1.0f)));
}

} // namespace

void ParityWarningOverlay::clearCache() noexcept {
  chunk_buffer_.clear();
  last_rendered_marker_count_ = 0;
}

void ParityWarningOverlay::ensureScratchCapacity() {
  if (scratch_reserved_) {
    return;
  }
  chunk_buffer_.reserve(kInitialChunkBufferReserve);
  scratch_reserved_ = true;
}

void ParityWarningOverlay::drawMarker(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::TileParityMarker &marker, float tile_px,
    ImFont *badge_font, float badge_font_size) const {
  const bool is_error =
      marker.worst_severity == Services::ParitySeverity::Error;
  const ImVec4 &accent =
      is_error ? SemanticColors::DANGER : SemanticColors::WARNING;

  const glm::vec2 s =
      camera.tileToScreen(Domain::Position{marker.x, marker.y, marker.z});
  const ImVec2 p_min(std::floor(s.x), std::floor(s.y));
  const ImVec2 p_max(std::floor(s.x + tile_px), std::floor(s.y + tile_px));

  // Low-zoom LOD: solid translucent wash for quick overview scanning
  if (tile_px < 8.0f) {
    draw_list->AddRectFilled(p_min, p_max,
                             toImU32WithAlpha(accent, is_error ? 0.55f : 0.45f));
    return;
  }

  // Translucent tile tint + crisp semantic border
  draw_list->AddRectFilled(p_min, p_max,
                           toImU32WithAlpha(accent, is_error ? 0.24f : 0.20f));
  const float border_thickness = tile_px >= 24.0f ? 2.0f : 1.5f;
  draw_list->AddRect(p_min, p_max, toImU32WithAlpha(accent, 0.92f), 0.0f, 0,
                     border_thickness);

  // Corner indicator shape (square badge for Error, triangle for Warning)
  const float corner = std::clamp(tile_px * 0.38f, 5.0f, 16.0f);
  const ImU32 badge_bg = toImU32WithAlpha(accent, 0.96f);
  const ImU32 badge_outline = IM_COL32(12, 12, 14, 220);

  if (is_error) {
    const ImVec2 b_min(p_max.x - corner, p_min.y);
    const ImVec2 b_max(p_max.x, p_min.y + corner);
    draw_list->AddRectFilled(b_min, b_max, badge_bg, 2.0f);
    draw_list->AddRect(b_min, b_max, badge_outline, 2.0f, 0, 1.0f);
  } else {
    const ImVec2 top_left(p_max.x - corner, p_min.y);
    const ImVec2 top_right(p_max.x, p_min.y);
    const ImVec2 bot_right(p_max.x, p_min.y + corner);
    draw_list->AddTriangleFilled(top_left, top_right, bot_right, badge_bg);
    draw_list->AddLine(top_left, bot_right, badge_outline, 1.0f);
  }

  // High-zoom ASCII-safe badge glyph ("!" for both, color + shape distinguish)
  if (badge_font != nullptr && tile_px >= 18.0f) {
    const float font_sz = std::clamp(badge_font_size, 8.0f, corner * 0.95f);
    const char *glyph = "!";
    const ImVec2 text_sz =
        badge_font->CalcTextSizeA(font_sz, FLT_MAX, 0.0f, glyph);
    const float cx =
        is_error ? (p_max.x - corner * 0.5f) : (p_max.x - corner * 0.34f);
    const float cy =
        is_error ? (p_min.y + corner * 0.5f) : (p_min.y + corner * 0.36f);
    const ImVec2 text_pos(std::round(cx - text_sz.x * 0.5f),
                          std::round(cy - text_sz.y * 0.5f));
    const ImVec4 fg_vec = SemanticColors::AccentButtonText(accent);
    const ImU32 fg = ImGui::ColorConvertFloat4ToU32(fg_vec);
    draw_list->AddText(badge_font, font_sz, text_pos, fg, glyph);
  }
}

void ParityWarningOverlay::render(ImDrawList *draw_list,
                                  const Domain::ICoordinateTransformer &camera,
                                  const Domain::ChunkedMap *map, int16_t floor,
                                  bool show_parity_warnings) {
  render(draw_list, camera, map, validator_, floor, show_parity_warnings);
}

void ParityWarningOverlay::render(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Domain::ChunkedMap *map,
    const Services::MapParityValidator *validator, int16_t floor,
    bool show_parity_warnings) {
  last_rendered_marker_count_ = 0;

  if (!show_parity_warnings || !draw_list || !map || !validator) {
    return;
  }
  if (validator->getCachedMapInstanceId() != map->getInstanceId() ||
      validator->getFloorMarkerCount(floor) == 0u) {
    return;
  }

  const float zoom = camera.getZoom();
  if (zoom < kMinZoom) {
    return;
  }

  ensureScratchCapacity();

  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  const Domain::Position tl = camera.screenToTile(vp_pos);
  const Domain::Position br = camera.screenToTile(vp_pos + vp_size);

  const int32_t max_map_x =
      (map->getWidth() > 0) ? (static_cast<int32_t>(map->getWidth()) - 1)
                            : kDefaultMaxCoord;
  const int32_t max_map_y =
      (map->getHeight() > 0) ? (static_cast<int32_t>(map->getHeight()) - 1)
                             : kDefaultMaxCoord;

  const int32_t raw_min_x = std::min(tl.x, br.x) - 1;
  const int32_t raw_max_x = std::max(tl.x, br.x) + 1;
  const int32_t raw_min_y = std::min(tl.y, br.y) - 1;
  const int32_t raw_max_y = std::max(tl.y, br.y) + 1;
  if (raw_max_x < 0 || raw_min_x > max_map_x || raw_max_y < 0 ||
      raw_min_y > max_map_y) {
    return;
  }

  const int32_t start_x = std::max<int32_t>(0, raw_min_x);
  const int32_t end_x = std::min<int32_t>(max_map_x, raw_max_x);
  const int32_t start_y = std::max<int32_t>(0, raw_min_y);
  const int32_t end_y = std::min<int32_t>(max_map_y, raw_max_y);

  const float tile_px = Config::Rendering::TILE_SIZE * zoom;
  ImFont *badge_font =
      UI::Typography::resolveFont(UI::Typography::Weight::Bold);
  const float badge_font_size =
      UI::Typography::getSize(UI::Typography::Role::Small);

  // 1) Visible chunk markers (O(visible chunks), zero full-map scan)
  chunk_buffer_.clear();
  map->getVisibleChunks(start_x, start_y, end_x, end_y, floor, chunk_buffer_);
  for (const Domain::Chunk *chunk : chunk_buffer_) {
    if (!chunk) {
      continue;
    }
    const int32_t cx = chunk->world_x >> 5;
    const int32_t cy = chunk->world_y >> 5;
    const auto markers = validator->getChunkTileMarkers(cx, cy, floor);
    for (const Services::TileParityMarker &marker : markers) {
      if (marker.x < start_x || marker.x > end_x || marker.y < start_y ||
          marker.y > end_y) {
        continue;
      }
      drawMarker(draw_list, camera, marker, tile_px, badge_font,
                 badge_font_size);
      last_rendered_marker_count_++;
    }
  }

  // 2) Global floor markers (e.g. zone-only tiles without allocated chunks)
  const auto global_markers = validator->getGlobalFloorMarkers(floor);
  for (const Services::TileParityMarker &marker : global_markers) {
    if (marker.x < start_x || marker.x > end_x || marker.y < start_y ||
        marker.y > end_y) {
      continue;
    }
    drawMarker(draw_list, camera, marker, tile_px, badge_font, badge_font_size);
    last_rendered_marker_count_++;
  }
}

} // namespace MapEditor::Presentation
