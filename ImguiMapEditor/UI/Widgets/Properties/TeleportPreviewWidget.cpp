#include "UI/Widgets/Properties/TeleportPreviewWidget.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/Properties/PropertyFormWidgets.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "Utils/PositionUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <imgui.h>
#include <optional>
#include <string>
#include <string_view>

namespace MapEditor::UI::Properties {

namespace {

constexpr float kTilePx = 32.0f;
constexpr int kFullGridTiles = 7;    // 7x7 = 224x224 px
constexpr int kCompactGridTiles = 5; // 5x5 = 160x160 px

void drawMiniTileItem(ImDrawList *dl, const Domain::Item &item,
                      ImVec2 cell_min, ImVec2 cell_max, int elevation_px,
                      const TeleportPreviewContext &ctx) {
  const Domain::ItemType *type = item.getType();
  if (!type && ctx.client_data) {
    type = ctx.client_data->getItemTypeByServerId(item.getServerId());
  }
  if (!type) {
    return;
  }

  const float elev = static_cast<float>(elevation_px);
  const ImVec2 shifted_min(cell_min.x - elev, cell_min.y - elev);
  const ImVec2 shifted_max(cell_max.x - elev, cell_max.y - elev);

  const auto indicator =
      Utils::resolveItemIndicator(type, ctx.client_data, ctx.technical_items);
  if (indicator != Core::TileIndicatorType::None) {
    drawMapTileIndicator(dl, indicator, shifted_min, shifted_max, 0.85f);
    return;
  }
  if (!ctx.sprite_manager) {
    return;
  }

  const bool uses_subtype =
      type->isFluidContainer() || type->isSplash() || type->isStackable();
  const std::optional<uint16_t> subtype =
      uses_subtype ? std::optional<uint16_t>(item.getSubtype()) : std::nullopt;
  const Rendering::Texture *tex =
      Utils::GetItemPreview(*ctx.sprite_manager, type, subtype, 0);
  if (!tex || !tex->isValid()) {
    return;
  }

  const float tw = static_cast<float>(std::clamp<uint32_t>(tex->getWidth(), 1u, 64u));
  const float th = static_cast<float>(std::clamp<uint32_t>(tex->getHeight(), 1u, 64u));
  const ImVec2 draw_min(shifted_max.x - tw, shifted_max.y - th);
  dl->AddImage(
      static_cast<ImTextureID>(static_cast<uintptr_t>(tex->id())),
      draw_min, shifted_max, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
      IM_COL32_WHITE);
}

void drawMiniTileCreature(ImDrawList *dl, const Domain::Creature &creature,
                          ImVec2 cell_max, int elevation_px,
                          const TeleportPreviewContext &ctx) {
  if (!ctx.client_data || !ctx.sprite_manager) {
    return;
  }
  const Utils::CreaturePreviewOptions opts{
      .kind = creature.is_npc ? Utils::CreaturePreviewKind::Npc
                              : Utils::CreaturePreviewKind::Monster,
      .animate = false,
      .elapsed_ms = 0,
  };
  const Utils::CreaturePreviewResult res =
      Domain::hasAppearance(creature.outfit)
          ? Utils::GetCreaturePreview(*ctx.client_data, *ctx.sprite_manager,
                                      creature.outfit, opts)
          : Utils::GetCreaturePreview(*ctx.client_data, *ctx.sprite_manager,
                                      creature.name, opts);
  if (!res.texture || !res.texture->isValid()) {
    return;
  }
  const float elev = static_cast<float>(elevation_px);
  const float tw = std::clamp(res.width, 1.0f, 64.0f);
  const float th = std::clamp(res.height, 1.0f, 64.0f);
  const ImVec2 draw_max(cell_max.x - elev, cell_max.y - elev);
  const ImVec2 draw_min(draw_max.x - tw, draw_max.y - th);
  dl->AddImage(
      static_cast<ImTextureID>(static_cast<uintptr_t>(res.texture->id())),
      draw_min, draw_max, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
      IM_COL32_WHITE);
}

void drawMiniTile(ImDrawList *dl, const Domain::Tile &tile, ImVec2 cell_min,
                  ImVec2 cell_max, const TeleportPreviewContext &ctx) {
  if (const Domain::Item *ground = tile.getGround()) {
    drawMiniTileItem(dl, *ground, cell_min, cell_max, 0, ctx);
  }

  int elevation = 0;
  for (const auto &stacked : tile.getItems()) {
    if (!stacked) {
      continue;
    }
    drawMiniTileItem(dl, *stacked, cell_min, cell_max, elevation, ctx);
    if (const Domain::ItemType *type = stacked->getType();
        type && type->hasElevation()) {
      elevation = std::min(elevation + static_cast<int>(type->elevation),
                           static_cast<int>(Config::Rendering::MAX_TILE_ELEVATION));
    }
  }

  if (const Domain::Creature *creature = tile.getCreature()) {
    drawMiniTileCreature(dl, *creature, cell_max, elevation, ctx);
  }
}

[[nodiscard]] ImVec4 centerAccentForStatus(TeleportDestStatus status) {
  switch (status) {
  case TeleportDestStatus::Walkable:
    return SemanticColors::SuccessText();
  case TeleportDestStatus::Blocking:
    return SemanticColors::WarningText();
  case TeleportDestStatus::VoidTile:
  case TeleportDestStatus::OutOfBounds:
    return SemanticColors::DangerText();
  case TeleportDestStatus::Unset:
  default:
    return ImGui::GetStyleColorVec4(ImGuiCol_Border);
  }
}

[[nodiscard]] std::string formatTileZoneFlags(const Domain::Tile &tile) {
  std::string out;
  auto append = [&](std::string_view tag) {
    if (!out.empty()) out += ", ";
    out.append(tag);
  };
  if (tile.hasFlag(Domain::TileFlag::ProtectionZone)) append("PZ");
  if (tile.hasFlag(Domain::TileFlag::NoPvp)) append("No-PvP");
  if (tile.hasFlag(Domain::TileFlag::NoLogout)) append("No-Logout");
  if (tile.hasFlag(Domain::TileFlag::PvpZone)) append("PvP");
  return out;
}

} // namespace

TeleportDestStatus evaluateTeleportDestination(
    const Domain::ChunkedMap *map,
    const std::optional<Domain::Position> &dest) noexcept {
  if (!dest.has_value()) {
    return TeleportDestStatus::Unset;
  }
  if (!map || !MapEditor::Utils::isWithinMapBounds(*map, *dest) ||
      dest->x > Config::Map::MAX_SIZE || dest->y > Config::Map::MAX_SIZE) {
    return TeleportDestStatus::OutOfBounds;
  }
  const Domain::Tile *tile = map->getTile(*dest);
  if (!tile || !tile->hasGround()) {
    return TeleportDestStatus::VoidTile;
  }
  return tile->isBlocking() ? TeleportDestStatus::Blocking
                            : TeleportDestStatus::Walkable;
}

std::optional<Domain::Position>
renderTeleportPreview(const std::optional<Domain::Position> &dest,
                      const TeleportPreviewContext &ctx) {
  std::optional<Domain::Position> clicked_dest;
  const TeleportDestStatus status = evaluateTeleportDestination(ctx.map, dest);

  if (ctx.sprite_manager) {
    ctx.sprite_manager->getUiSpriteFactory().ensureGeneration(
        ctx.sprite_manager->getGeneration());
  }

  const int grid_n = ctx.compact ? kCompactGridTiles : kFullGridTiles;
  const int half = grid_n / 2;
  const float preview_px = kTilePx * static_cast<float>(grid_n);

  const float avail_w = ImGui::GetContentRegionAvail().x;
  const bool side_by_side = !ctx.compact || (avail_w >= preview_px + 132.0f);

  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const ImVec2 preview_max(origin.x + preview_px, origin.y + preview_px);
  const bool clicked_canvas =
      ImGui::InvisibleButton("##TelePreviewCanvas", ImVec2(preview_px, preview_px));
  const bool preview_hovered =
      ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec4 frame_bg = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
  const ImVec4 bg_vec = SemanticColors::IsLightTheme()
                            ? SemanticColors::Darken(frame_bg, 0.04f)
                            : SemanticColors::Darken(frame_bg, 0.08f);
  const ImU32 bg_col = ImGui::ColorConvertFloat4ToU32(bg_vec);
  const ImVec4 border_vec = ImGui::GetStyleColorVec4(ImGuiCol_Border);
  const ImU32 grid_col = ImGui::ColorConvertFloat4ToU32(
      ImVec4(border_vec.x, border_vec.y, border_vec.z, 0.35f));
  const ImU32 oob_fill = ImGui::ColorConvertFloat4ToU32(
      SemanticColors::FieldTint(SemanticColors::DANGER, 0.12f));

  dl->AddRectFilled(origin, preview_max, bg_col, 3.0f);

  // Render tiles in painter's order (NW -> SE) clipped strictly to preview rect
  if (dest.has_value() && ctx.map != nullptr) {
    dl->PushClipRect(origin, preview_max, true);
    for (int32_t dy = -half; dy <= half; ++dy) {
      const int64_t ty = static_cast<int64_t>(dest->y) + dy;
      for (int32_t dx = -half; dx <= half; ++dx) {
        const int64_t tx = static_cast<int64_t>(dest->x) + dx;
        const ImVec2 cell_min(
            origin.x + static_cast<float>(dx + half) * kTilePx,
            origin.y + static_cast<float>(dy + half) * kTilePx);
        const ImVec2 cell_max(cell_min.x + kTilePx, cell_min.y + kTilePx);

        if (!MapEditor::Utils::isWithinMapBounds(*ctx.map, tx, ty, dest->z)) {
          dl->AddRectFilled(cell_min, cell_max, oob_fill);
          dl->AddLine(cell_min, cell_max, grid_col);
          continue;
        }
        if (const Domain::Tile *tile = ctx.map->getTile(
                static_cast<int32_t>(tx), static_cast<int32_t>(ty), dest->z)) {
          drawMiniTile(dl, *tile, cell_min, cell_max, ctx);
        }
      }
    }
    dl->PopClipRect();
  }

  // Draw subtle tile grid overlay
  for (int i = 1; i < grid_n; ++i) {
    const float offset = kTilePx * static_cast<float>(i);
    dl->AddLine(ImVec2(origin.x + offset, origin.y),
                ImVec2(origin.x + offset, preview_max.y), grid_col);
    dl->AddLine(ImVec2(origin.x, origin.y + offset),
                ImVec2(preview_max.x, origin.y + offset), grid_col);
  }

  // Interactive hover cell & click-to-recenter
  std::optional<Domain::Position> hovered_pos;
  bool hovered_in_bounds = false;
  if (preview_hovered && dest.has_value() && ctx.map != nullptr) {
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    if (ImGui::IsMousePosValid(&mouse)) {
      const int cx = std::clamp(
          static_cast<int>(std::floor((mouse.x - origin.x) / kTilePx)), 0,
          grid_n - 1);
      const int cy = std::clamp(
          static_cast<int>(std::floor((mouse.y - origin.y) / kTilePx)), 0,
          grid_n - 1);
      const int64_t tx = static_cast<int64_t>(dest->x) + (cx - half);
      const int64_t ty = static_cast<int64_t>(dest->y) + (cy - half);
      hovered_in_bounds =
          MapEditor::Utils::isWithinMapBounds(*ctx.map, tx, ty, dest->z);
      hovered_pos = Domain::Position{static_cast<int32_t>(tx),
                                     static_cast<int32_t>(ty), dest->z};
      const ImVec2 hmin(origin.x + static_cast<float>(cx) * kTilePx,
                        origin.y + static_cast<float>(cy) * kTilePx);
      const ImVec2 hmax(hmin.x + kTilePx, hmin.y + kTilePx);
      if (hovered_in_bounds) {
        const ImVec4 hover_fill =
            SemanticColors::FieldTint(SemanticColors::INFO, 0.16f);
        dl->AddRectFilled(hmin, hmax, ImGui::ColorConvertFloat4ToU32(hover_fill));
        dl->AddRect(hmin, hmax, ImGui::ColorConvertFloat4ToU32(SemanticColors::INFO),
                    0.0f, 0, 1.5f);
        if (clicked_canvas) {
          clicked_dest = hovered_pos;
        }
      }
    }
  }

  // Highlight center destination cell + outer border
  const ImVec2 center_min(origin.x + static_cast<float>(half) * kTilePx,
                          origin.y + static_cast<float>(half) * kTilePx);
  const ImVec2 center_max(center_min.x + kTilePx, center_min.y + kTilePx);
  const ImU32 center_col =
      ImGui::ColorConvertFloat4ToU32(centerAccentForStatus(status));
  dl->AddRect(center_min, center_max, center_col, 0.0f, 0, 2.0f);
  dl->AddRect(origin, preview_max, ImGui::GetColorU32(ImGuiCol_Border), 3.0f);

  if (preview_hovered) {
    std::string tip;
    if (hovered_pos.has_value()) {
      tip = hovered_in_bounds
                ? std::format("Click to set destination: ({}, {}, {})",
                              hovered_pos->x, hovered_pos->y, hovered_pos->z)
                : std::format("Out of bounds ({}, {}, {})", hovered_pos->x,
                              hovered_pos->y, hovered_pos->z);
    } else if (dest.has_value()) {
      tip = std::format("{}x{} Preview centered on ({}, {}, {})", grid_n,
                        grid_n, dest->x, dest->y, dest->z);
    } else {
      tip = "No teleport destination set";
    }
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(tip.c_str());
    ImGui::EndTooltip();
  }

  // Metadata column: clean native icon + semantic text (no SaaS pills)
  if (side_by_side) {
    ImGui::SameLine();
  } else {
    ImGui::Spacing();
  }

  ImGui::BeginGroup();
  const char *status_icon = ICON_FA_LOCATION_CROSSHAIRS;
  const char *status_label = "Unset";
  ImVec4 status_col = SemanticColors::MutedText();
  const char *status_tooltip = "Teleport destination is not configured";
  switch (status) {
  case TeleportDestStatus::Walkable:
    status_icon = ICON_FA_CHECK;
    status_label = "Walkable";
    status_col = SemanticColors::SuccessText();
    status_tooltip = "Destination tile has ground and is walkable";
    break;
  case TeleportDestStatus::Blocking:
    status_icon = ICON_FA_BAN;
    status_label = "Blocking";
    status_col = SemanticColors::WarningText();
    status_tooltip = "Destination tile contains a blocking item or ground";
    break;
  case TeleportDestStatus::VoidTile:
    status_icon = ICON_FA_TRIANGLE_EXCLAMATION;
    status_label = "Void / Out of bounds";
    status_col = SemanticColors::DangerText();
    status_tooltip = "Destination tile is empty or has no ground";
    break;
  case TeleportDestStatus::OutOfBounds:
    status_icon = ICON_FA_CIRCLE_EXCLAMATION;
    status_label = "Void / Out of bounds";
    status_col = SemanticColors::DangerText();
    status_tooltip = "Destination coordinates are outside map bounds";
    break;
  case TeleportDestStatus::Unset:
  default:
    break;
  }

  {
    Typography::ScopedFont bold_font(Typography::Role::Body,
                                     Typography::Weight::Bold);
    const std::string status_line = std::format("{} {}", status_icon, status_label);
    ImGui::TextColored(status_col, "%s", status_line.c_str());
  }
  setPropertyTooltipOnHover(status_tooltip);

  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const std::string coord_txt =
        dest.has_value()
            ? std::format("Target: {}, {}, {}", dest->x, dest->y, dest->z)
            : std::string("Target: (none)");
    ImGui::TextColored(SemanticColors::MutedText(), "%s", coord_txt.c_str());

    if (dest.has_value() && ctx.map != nullptr &&
        status != TeleportDestStatus::OutOfBounds) {
      if (const Domain::Tile *tile = ctx.map->getTile(*dest)) {
        const size_t total_items =
            (tile->hasGround() ? 1u : 0u) + tile->getItemCount();
        const std::string items_txt =
            tile->hasGround()
                ? std::format("Items: {}", total_items)
                : std::format("No ground ({} stacked)", tile->getItemCount());
        ImGui::TextColored(SemanticColors::MutedText(), "%s", items_txt.c_str());

        if (tile->isHouseTile()) {
          const std::string house_txt =
              std::format("House ID: {}", tile->getHouseId());
          ImGui::TextColored(SemanticColors::MutedText(), "%s",
                             house_txt.c_str());
        }
        if (const std::string zones = formatTileZoneFlags(*tile); !zones.empty()) {
          const std::string zone_txt = std::format("Zone: {}", zones);
          ImGui::TextColored(SemanticColors::MutedText(), "%s", zone_txt.c_str());
        }
      }
    }

    ImGui::Spacing();
    if (ctx.picking_active) {
      ImGui::TextColored(SemanticColors::InfoText(),
                         "Click any map tile to pick...");
    } else if (dest.has_value() && ctx.map != nullptr) {
      ImGui::TextColored(SemanticColors::MutedText(),
                         "Click preview tile to recenter");
    }
  }
  ImGui::EndGroup();

  return clicked_dest;
}

bool renderTeleportPickBanner(bool modal_popup_open) {
  namespace SC = SemanticColors;
  const ImGuiViewport *vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(
      ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + 14.0f),
      ImGuiCond_Always, ImVec2(0.5f, 0.0f));
  ImGui::PushStyleColor(ImGuiCol_WindowBg, SC::BadgeBg(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_Border, SC::INFO);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.5f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);

  bool cancel_requested = false;
  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
      ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDocking;
  if (ImGui::Begin("##TeleportPickBanner", nullptr, flags)) {
    Typography::ScopedFont body_font(Typography::Role::Body);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(
        SC::InfoText(),
        ICON_FA_EYE_DROPPER
        " Pick Teleport Destination: Click any tile (PageUp/PageDown floor, Esc to cancel)");
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) {
      cancel_requested = true;
    }
  }
  ImGui::End();
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor(2);

  if (!cancel_requested && !modal_popup_open &&
      !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) &&
      ImGui::IsKeyPressed(ImGuiKey_Escape)) {
    cancel_requested = true;
  }
  return cancel_requested;
}

} // namespace MapEditor::UI::Properties
