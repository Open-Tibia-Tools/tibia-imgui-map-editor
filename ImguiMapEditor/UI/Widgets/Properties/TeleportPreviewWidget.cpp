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
#include "UI/Widgets/Properties/PropertyHeaderWidget.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "Utils/PositionUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <imgui.h>
#include <optional>
#include <string_view>

namespace MapEditor::UI::Properties {

namespace {

constexpr float kTilePx = 32.0f;
constexpr float kPreviewPx = kTilePx * 3.0f; // 96x96 px (3x3 tiles)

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

void renderTeleportPreview(const std::optional<Domain::Position> &dest,
                           const TeleportPreviewContext &ctx) {
  const TeleportDestStatus status = evaluateTeleportDestination(ctx.map, dest);

  if (ctx.sprite_manager) {
    ctx.sprite_manager->getUiSpriteFactory().ensureGeneration(
        ctx.sprite_manager->getGeneration());
  }

  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const ImVec2 preview_max(origin.x + kPreviewPx, origin.y + kPreviewPx);
  ImGui::Dummy(ImVec2(kPreviewPx, kPreviewPx));
  const bool preview_hovered = ImGui::IsItemHovered();

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec4 frame_bg = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
  const ImVec4 bg_vec = SemanticColors::IsLightTheme()
                            ? SemanticColors::Darken(frame_bg, 0.04f)
                            : SemanticColors::Darken(frame_bg, 0.08f);
  const ImU32 bg_col = ImGui::ColorConvertFloat4ToU32(bg_vec);
  const ImVec4 border_vec = ImGui::GetStyleColorVec4(ImGuiCol_Border);
  const ImU32 grid_col = ImGui::ColorConvertFloat4ToU32(
      ImVec4(border_vec.x, border_vec.y, border_vec.z, 0.45f));
  const ImU32 oob_fill = ImGui::ColorConvertFloat4ToU32(
      SemanticColors::FieldTint(SemanticColors::DANGER, 0.12f));

  dl->AddRectFilled(origin, preview_max, bg_col, 3.0f);

  // Draw 3x3 grid background lines
  for (int i = 1; i <= 2; ++i) {
    const float offset = kTilePx * static_cast<float>(i);
    dl->AddLine(ImVec2(origin.x + offset, origin.y),
                ImVec2(origin.x + offset, preview_max.y), grid_col);
    dl->AddLine(ImVec2(origin.x, origin.y + offset),
                ImVec2(preview_max.x, origin.y + offset), grid_col);
  }

  // Render tiles in painter's order (NW -> SE) clipped strictly to 96x96
  if (dest.has_value() && ctx.map != nullptr) {
    dl->PushClipRect(origin, preview_max, true);
    for (int32_t dy = -1; dy <= 1; ++dy) {
      const int64_t ty = static_cast<int64_t>(dest->y) + dy;
      for (int32_t dx = -1; dx <= 1; ++dx) {
        const int64_t tx = static_cast<int64_t>(dest->x) + dx;
        const ImVec2 cell_min(origin.x + static_cast<float>(dx + 1) * kTilePx,
                              origin.y + static_cast<float>(dy + 1) * kTilePx);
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

  // Highlight center destination cell
  const ImVec2 center_min(origin.x + kTilePx, origin.y + kTilePx);
  const ImVec2 center_max(center_min.x + kTilePx, center_min.y + kTilePx);
  const ImU32 center_col =
      ImGui::ColorConvertFloat4ToU32(centerAccentForStatus(status));
  dl->AddRect(center_min, center_max, center_col, 0.0f, 2.0f);
  dl->AddRect(origin, preview_max, ImGui::GetColorU32(ImGuiCol_Border), 3.0f);

  if (preview_hovered) {
    std::array<char, 96> tip{};
    size_t len = 0;
    if (dest.has_value()) {
      const auto res = std::format_to_n(
          tip.data(), tip.size() - 1, "3x3 Preview centered on ({}, {}, {})",
          dest->x, dest->y, dest->z);
      len = static_cast<size_t>(res.out - tip.data());
    } else {
      constexpr std::string_view kNoDest = "No teleport destination set";
      len = std::min(kNoDest.size(), tip.size() - 1);
      std::copy_n(kNoDest.data(), len, tip.data());
    }
    tip[len] = '\0';
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(tip.data(), tip.data() + len);
    ImGui::EndTooltip();
  }

  // Right side: live walkability status pill + target coordinate readout
  ImGui::SameLine();
  ImGui::BeginGroup();
  const char *pill_tooltip = "";
  switch (status) {
  case TeleportDestStatus::Walkable:
    renderStatusPill("Walkable", SemanticColors::SAVED,
                     SemanticColors::SuccessText(), ICON_FA_CHECK);
    pill_tooltip = "Destination tile has ground and is walkable";
    break;
  case TeleportDestStatus::Blocking:
    renderStatusPill("Blocking", SemanticColors::WARNING,
                     SemanticColors::WarningText(), ICON_FA_BAN);
    pill_tooltip = "Destination tile contains a blocking item or ground";
    break;
  case TeleportDestStatus::VoidTile:
    renderStatusPill("Void / Out of bounds", SemanticColors::DANGER,
                     SemanticColors::DangerText(), ICON_FA_TRIANGLE_EXCLAMATION);
    pill_tooltip = "Destination tile is empty or has no ground";
    break;
  case TeleportDestStatus::OutOfBounds:
    renderStatusPill("Void / Out of bounds", SemanticColors::DANGER,
                     SemanticColors::DangerText(), ICON_FA_CIRCLE_EXCLAMATION);
    pill_tooltip = "Destination coordinates are outside map bounds";
    break;
  case TeleportDestStatus::Unset:
  default:
    renderStatusPill("Unset", SemanticColors::MUTED,
                     SemanticColors::MutedText(), ICON_FA_LOCATION_CROSSHAIRS);
    pill_tooltip = "Teleport destination is not configured";
    break;
  }
  Utils::SetTooltipOnHover(pill_tooltip);

  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    std::array<char, 64> coord_buf{};
    size_t len = 0;
    if (dest.has_value()) {
      const auto res = std::format_to_n(
          coord_buf.data(), coord_buf.size() - 1, "Target: {}, {}, {}",
          dest->x, dest->y, dest->z);
      len = static_cast<size_t>(res.out - coord_buf.data());
    } else {
      constexpr std::string_view kNone = "Target: (none)";
      len = std::min(kNone.size(), coord_buf.size() - 1);
      std::copy_n(kNone.data(), len, coord_buf.data());
    }
    coord_buf[len] = '\0';
    ImGui::TextColored(SemanticColors::MutedText(), "%.*s",
                       static_cast<int>(len), coord_buf.data());

    if (ctx.picking_active) {
      ImGui::TextColored(SemanticColors::InfoText(),
                         "Click any map tile to pick...");
    }
  }
  ImGui::EndGroup();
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
