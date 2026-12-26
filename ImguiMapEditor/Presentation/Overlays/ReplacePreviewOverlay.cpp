#include "Presentation/Overlays/ReplacePreviewOverlay.h"

#include "Core/Config.h"
#include "Core/FloorIterator.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/ItemType.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/PreviewUtils.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace MapEditor::Presentation {

namespace {

using Domain::Replace::PlannedOpKind;
using Domain::Replace::ReplacePreviewSnapshot;
using Domain::Replace::ReplacePreviewTileOp;

struct OpPaletteColors {
  ImU32 ghost_tint = 0;
  ImU32 wash_fill = 0;
  ImU32 highlight_fill = 0;
  ImU32 outline = 0;
  ImU32 cross_line = 0;
};

[[nodiscard]] ImU32 withAlpha(const ImVec4 &c, float alpha) noexcept {
  return ImGui::ColorConvertFloat4ToU32(
      ImVec4(c.x, c.y, c.z, std::clamp(alpha, 0.0f, 1.0f)));
}

[[nodiscard]] ImU32 makeGhostTint(const ImVec4 &semantic) noexcept {
  constexpr float kTintMix = 0.14f;
  const float r = 1.0f * (1.0f - kTintMix) + semantic.x * kTintMix;
  const float g = 1.0f * (1.0f - kTintMix) + semantic.y * kTintMix;
  const float b = 1.0f * (1.0f - kTintMix) + semantic.z * kTintMix;
  return ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, 0.82f));
}

[[nodiscard]] OpPaletteColors buildOpColors(PlannedOpKind kind) noexcept {
  ImVec4 base = SemanticColors::InfoText();
  switch (kind) {
  case PlannedOpKind::Replace:
    base = SemanticColors::InfoText();
    break;
  case PlannedOpKind::AddToTile:
    base = SemanticColors::SuccessText();
    break;
  case PlannedOpKind::Remove:
    base = SemanticColors::DangerText();
    break;
  }

  return OpPaletteColors{
      .ghost_tint = makeGhostTint(base),
      .wash_fill =
          withAlpha(base, kind == PlannedOpKind::Remove ? 0.24f : 0.12f),
      .highlight_fill =
          withAlpha(base, kind == PlannedOpKind::Remove ? 0.34f : 0.28f),
      .outline = withAlpha(base, 0.88f),
      .cross_line = withAlpha(base, 0.86f),
  };
}

[[nodiscard]] bool isTileInViewport(const glm::vec2 &screen_pos,
                                    const glm::vec2 &vp_pos,
                                    const glm::vec2 &vp_size,
                                    float margin) noexcept {
  return screen_pos.x + margin >= vp_pos.x &&
         screen_pos.x - margin <= vp_pos.x + vp_size.x &&
         screen_pos.y + margin >= vp_pos.y &&
         screen_pos.y - margin <= vp_pos.y + vp_size.y;
}

void drawGhostSprite(ImDrawList *draw_list, const ReplacePreviewTileOp &op,
                     const glm::vec2 &tile_origin, float tile_px, float zoom,
                     const Services::ClientDataService *client_data,
                     Services::SpriteManager *sprite_manager,
                     ImU32 tint_col) {
  if (op.target_id == 0u || !client_data || !sprite_manager) {
    return;
  }
  const Domain::ItemType *item_type =
      client_data->getItemTypeByServerId(op.target_id);
  if (!item_type) {
    return;
  }
  Rendering::Texture *tex =
      UI::Utils::GetItemPreview(*sprite_manager, item_type);
  if (!tex || tex->id() == 0u) {
    return;
  }

  const float offset_x = static_cast<float>(item_type->draw_offset_x) * zoom;
  const float offset_y = static_cast<float>(item_type->draw_offset_y) * zoom;
  const float se_x = tile_origin.x + tile_px - offset_x;
  const float se_y = tile_origin.y + tile_px - offset_y;
  const float draw_w = static_cast<float>(tex->getWidth()) * zoom;
  const float draw_h = static_cast<float>(tex->getHeight()) * zoom;
  const float draw_x = std::floor(se_x - draw_w);
  const float draw_y = std::floor(se_y - draw_h);
  const float snapped_w = std::max(1.0f, std::floor(se_x) - draw_x);
  const float snapped_h = std::max(1.0f, std::floor(se_y) - draw_y);
  const auto tex_id =
      static_cast<ImTextureID>(static_cast<uintptr_t>(tex->id()));

  draw_list->AddImage(tex_id, ImVec2(draw_x, draw_y),
                      ImVec2(draw_x + snapped_w, draw_y + snapped_h),
                      ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), tint_col);
}

void drawRemoveCross(ImDrawList *draw_list, const ImVec2 &p0, const ImVec2 &p1,
                     ImU32 color, float thickness) {
  const float inset = std::min(3.0f, (p1.x - p0.x) * 0.15f);
  const ImVec2 a0(p0.x + inset, p0.y + inset);
  const ImVec2 a1(p1.x - inset, p1.y - inset);
  const ImVec2 b0(p1.x - inset, p0.y + inset);
  const ImVec2 b1(p0.x + inset, p1.y - inset);
  draw_list->AddLine(a0, a1, color, thickness);
  draw_list->AddLine(b0, b1, color, thickness);
}

} // namespace

void ReplacePreviewOverlay::setPreviewSnapshot(
    const ReplacePreviewSnapshot *snapshot, bool hold_before) noexcept {
  snapshot_ = snapshot;
  hold_before_ = hold_before;
}

void ReplacePreviewOverlay::clear() noexcept {
  snapshot_ = nullptr;
  hold_before_ = false;
}

bool ReplacePreviewOverlay::hasActivePreview() const noexcept {
  return snapshot_ != nullptr && snapshot_->enabled && !hold_before_ &&
         !snapshot_->empty();
}

glm::vec2 ReplacePreviewOverlay::computeTileScreenOrigin(
    const Domain::Position &pos, int current_floor, const glm::vec2 &camera_pos,
    const glm::vec2 &viewport_pos, const glm::vec2 &viewport_size,
    float zoom) noexcept {
  const float floor_offset =
      Core::FloorIterator::getFloorOffset(current_floor, pos.z) * zoom;
  glm::vec2 local_offset(static_cast<float>(pos.x) - camera_pos.x,
                         static_cast<float>(pos.y) - camera_pos.y);
  local_offset *= Config::Rendering::TILE_SIZE * zoom;
  local_offset.x -= floor_offset;
  local_offset.y -= floor_offset;
  return viewport_pos + viewport_size * 0.5f + local_offset;
}

void ReplacePreviewOverlay::render(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager,
    const Services::ViewSettings *view_settings, bool show_all_floors,
    Core::FloorVisibilityMode floor_visibility_mode) const {
  render(ReplacePreviewRenderRequest{
      .draw_list = draw_list,
      .camera = &camera,
      .client_data = client_data,
      .sprite_manager = sprite_manager,
      .view_settings = view_settings,
      .snapshot = snapshot_,
      .hold_before = hold_before_,
      .show_all_floors = show_all_floors,
      .floor_visibility_mode = floor_visibility_mode,
  });
}

void ReplacePreviewOverlay::render(
    const ReplacePreviewRenderRequest &req) const {
  const ReplacePreviewSnapshot *snapshot =
      req.snapshot != nullptr ? req.snapshot : snapshot_;
  const bool hold_before =
      req.snapshot != nullptr ? req.hold_before : hold_before_;

  if (!req.draw_list || !req.camera || !snapshot || !snapshot->enabled ||
      hold_before || snapshot->empty()) {
    return;
  }
  if (req.view_settings && req.view_settings->show_as_minimap) {
    return;
  }

  const float zoom = req.camera->getZoom();
  if (!(zoom > 0.0f) || !std::isfinite(zoom)) {
    return;
  }

  const int current_floor = req.camera->getCurrentFloor();
  const Core::FloorVisibilityRange floor_range =
      Core::FloorIterator::calculateRangeWithToggle(
          current_floor, req.show_all_floors, req.floor_visibility_mode);

  const glm::vec2 camera_pos = req.camera->getCameraPosition();
  const glm::vec2 vp_pos = req.camera->getViewportPos();
  const glm::vec2 vp_size = req.camera->getViewportSize();
  const float tile_px = Config::Rendering::TILE_SIZE * zoom;

  const bool highlight_only =
      snapshot->highlight_only || tile_px < kFarZoomHighlightThresholdPx ||
      snapshot->total_affected_tiles > kMaxGhostSpriteTiles ||
      snapshot->ops.size() > kMaxGhostSpriteOps;
  const float cull_margin = highlight_only ? tile_px : tile_px * 3.0f;
  const float outline_thickness = std::clamp(zoom * 1.4f, 1.0f, 2.2f);
  const float cross_thickness = std::clamp(zoom * 1.5f, 1.0f, 2.5f);

  const OpPaletteColors replace_colors = buildOpColors(PlannedOpKind::Replace);
  const OpPaletteColors add_colors = buildOpColors(PlannedOpKind::AddToTile);
  const OpPaletteColors remove_colors = buildOpColors(PlannedOpKind::Remove);
  auto colorsFor = [&](PlannedOpKind kind) noexcept -> const OpPaletteColors & {
    switch (kind) {
    case PlannedOpKind::Replace:
      return replace_colors;
    case PlannedOpKind::AddToTile:
      return add_colors;
    case PlannedOpKind::Remove:
      return remove_colors;
    }
    return replace_colors;
  };

  // Single zero-allocation pass to find which visible floors actually have ops.
  uint16_t present_floors_mask = 0u;
  for (const ReplacePreviewTileOp &op : snapshot->ops) {
    if (op.pos.z >= floor_range.end_z && op.pos.z <= floor_range.start_z &&
        op.pos.z >= Config::Map::MIN_FLOOR &&
        op.pos.z <= Config::Map::MAX_FLOOR) {
      present_floors_mask |=
          static_cast<uint16_t>(1u << static_cast<uint16_t>(op.pos.z));
    }
  }
  if (present_floors_mask == 0u) {
    return;
  }

  // Tibia painter's order: deepest visible floor (start_z) up to current
  // (end_z). Within each floor, snapshot->ops is already sorted by (y, x).
  for (int z = floor_range.start_z; z >= floor_range.end_z; --z) {
    if ((present_floors_mask & static_cast<uint16_t>(1u << z)) == 0u) {
      continue;
    }

    bool has_last_highlight_pos = false;
    Domain::Position last_highlight_pos{};

    for (const ReplacePreviewTileOp &op : snapshot->ops) {
      if (op.pos.z != z) {
        continue;
      }
      if (highlight_only && has_last_highlight_pos &&
          op.pos == last_highlight_pos) {
        continue;
      }

      const glm::vec2 origin = computeTileScreenOrigin(
          op.pos, current_floor, camera_pos, vp_pos, vp_size, zoom);
      if (!isTileInViewport(origin, vp_pos, vp_size, cull_margin)) {
        continue;
      }

      const ImVec2 p0(origin.x, origin.y);
      const ImVec2 p1(origin.x + tile_px, origin.y + tile_px);
      const OpPaletteColors &colors = colorsFor(op.kind);

      if (highlight_only) {
        req.draw_list->AddRectFilled(p0, p1, colors.highlight_fill, 0.0f);
        if (tile_px >= 4.0f) {
          req.draw_list->AddRect(p0, p1, colors.outline, 0.0f, ImDrawFlags_None,
                                 1.0f);
        }
        if (op.kind == PlannedOpKind::Remove && tile_px >= 8.0f) {
          drawRemoveCross(req.draw_list, p0, p1, colors.cross_line, 1.0f);
        }
        last_highlight_pos = op.pos;
        has_last_highlight_pos = true;
        continue;
      }

      if (op.kind == PlannedOpKind::Replace ||
          op.kind == PlannedOpKind::AddToTile) {
        drawGhostSprite(req.draw_list, op, origin, tile_px, zoom,
                        req.client_data, req.sprite_manager, colors.ghost_tint);
        req.draw_list->AddRectFilled(p0, p1, colors.wash_fill, 0.0f);
        req.draw_list->AddRect(p0, p1, colors.outline, 0.0f, ImDrawFlags_None,
                               outline_thickness);
      } else {
        req.draw_list->AddRectFilled(p0, p1, colors.wash_fill, 0.0f);
        req.draw_list->AddRect(p0, p1, colors.outline, 0.0f, ImDrawFlags_None,
                               outline_thickness);
        drawRemoveCross(req.draw_list, p0, p1, colors.cross_line,
                        cross_thickness);
      }
    }
  }
}

} // namespace MapEditor::Presentation
