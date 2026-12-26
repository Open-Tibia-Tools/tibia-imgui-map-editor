#include "UI/Dialogs/Properties/BrowseFieldEntitiesSection.h"

#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/Properties/BrowseFieldContextMenu.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/Properties/PropertyHeaderWidget.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <imgui.h>
#include <string>
#include <vector>

namespace MapEditor::UI::BrowseFieldEntitiesSection {

namespace {

namespace SC = SemanticColors;

constexpr float kEntityRowH = 38.0f;
constexpr float kEntityIconSz = 30.0f;
constexpr float kMarkerRowH = 26.0f;
constexpr float kEmptyChildH = 34.0f;

struct CollectedMarkers {
  const Domain::Creature *creature = nullptr;
  const Domain::Spawn *spawn = nullptr;
  std::vector<const Domain::ChunkedMap::Waypoint *> waypoints;
  std::vector<const Domain::ChunkedMap::Town *> towns;

  [[nodiscard]] size_t totalCount() const noexcept {
    return (creature ? 1u : 0u) + (spawn ? 1u : 0u) + waypoints.size() +
           towns.size();
  }
};

[[nodiscard]] CollectedMarkers collectMarkers(const Context &ctx) {
  CollectedMarkers out{};
  if (ctx.tile) {
    out.creature = ctx.tile->getCreature();
    out.spawn = ctx.tile->getSpawn();
  }
  if (ctx.map && ctx.tile_pos.isValid()) {
    for (const auto &wp : ctx.map->getWaypoints()) {
      if (wp.position == ctx.tile_pos) {
        out.waypoints.push_back(&wp);
      }
    }
    for (const auto &town : ctx.map->getTowns()) {
      if (town.temple_position == ctx.tile_pos) {
        out.towns.push_back(&town);
      }
    }
  }
  return out;
}

void drawIconFrame(ImDrawList *dl, ImVec2 icon_min, ImVec2 icon_max,
                   ImU32 fill_col) {
  dl->AddRectFilled(icon_min, icon_max, fill_col, 2.0f);
  dl->AddRect(icon_min, icon_max, ImGui::GetColorU32(ImGuiCol_Border), 2.0f);
}

void drawCenteredGlyph(ImDrawList *dl, ImVec2 box_min, ImVec2 box_max,
                       const char *glyph, ImU32 color) {
  const ImVec2 sz = ImGui::CalcTextSize(glyph);
  dl->AddText(
      ImVec2(std::floor(box_min.x + (box_max.x - box_min.x - sz.x) * 0.5f),
             std::floor(box_min.y + (box_max.y - box_min.y - sz.y) * 0.5f)),
      color, glyph);
}

void renderCreatureRow(const Domain::Creature &creature, const Context &ctx,
                       BrowseFieldAction &action) {
  ImGui::PushID("BFEntityCreature");
  const ImVec2 row_min = ImGui::GetCursorScreenPos();
  const float avail_w = std::max(120.0f, ImGui::GetContentRegionAvail().x);
  const ImVec2 row_max(row_min.x + avail_w, row_min.y + kEntityRowH);

  if (ImGui::Selectable("##CreatureRowSel", false,
                        ImGuiSelectableFlags_AllowDoubleClick,
                        ImVec2(avail_w, kEntityRowH)) &&
      ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
    action = BrowseFieldAction{
        .kind = BrowseFieldActionKind::OpenCreatureProperties,
        .item_instance_id = creature.getInstanceId(),
    };
  }
  const bool is_hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);
  BrowseFieldContextMenu::renderCreatureContextMenu(
      creature,
      BrowseFieldContextMenu::EntityMenuContext{
          .tile = ctx.tile,
          .tile_pos = ctx.tile_pos,
          .client_data = ctx.client_data,
          .sprite_manager = ctx.sprite_manager,
          .brushes = ctx.brushes,
          .brush_controller = ctx.brush_controller,
          .technical_items = ctx.technical_items,
      },
      action);
  if (is_hovered && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(
        "Double-click to edit creature properties (Right-click for options)");
    ImGui::EndTooltip();
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(row_min, row_max, true);

  const float icon_y = std::floor(row_min.y + (kEntityRowH - kEntityIconSz) * 0.5f);
  const ImVec2 icon_min(row_min.x + 4.0f, icon_y);
  const ImVec2 icon_max(icon_min.x + kEntityIconSz, icon_min.y + kEntityIconSz);
  drawIconFrame(dl, icon_min, icon_max, ImGui::GetColorU32(ImGuiCol_FrameBg));

  bool drew_sprite = false;
  if (ctx.client_data && ctx.sprite_manager) {
    const Properties::PropertyHeaderContext hdr_ctx{
        .client_data = ctx.client_data,
        .sprite_manager = ctx.sprite_manager,
        .technical_items = ctx.technical_items,
    };
    if (const auto *tex = Properties::resolveCreatureDirectionTexture(
            creature, hdr_ctx, creature.direction);
        tex && tex->isValid()) {
      const Utils::FittedRect fit = Utils::FitSpriteInSlot(
          ImVec2(icon_min.x + 2.0f, icon_min.y + 2.0f),
          ImVec2(icon_max.x - 2.0f, icon_max.y - 2.0f),
          static_cast<float>(std::max<uint32_t>(1u, tex->getWidth())),
          static_cast<float>(std::max<uint32_t>(1u, tex->getHeight())));
      dl->AddImage(static_cast<ImTextureID>(static_cast<uintptr_t>(tex->id())),
                   ImVec2(fit.min_x, fit.min_y), ImVec2(fit.max_x, fit.max_y),
                   ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE);
      drew_sprite = true;
    }
  }
  if (!drew_sprite) {
    const ImU32 glyph_col = ImGui::ColorConvertFloat4ToU32(
        creature.is_npc ? SC::InfoText() : SC::DangerText());
    drawCenteredGlyph(dl, icon_min, icon_max,
                      creature.is_npc ? ICON_FA_USER : ICON_FA_DRAGON,
                      glyph_col);
  }

  const float text_x = icon_max.x + 8.0f;
  const char *display_name =
      creature.name.empty() ? "Unnamed Creature" : creature.name.c_str();
  {
    Typography::ScopedFont bold_f(Typography::Role::Body,
                                  Typography::Weight::Bold);
    dl->AddText(ImVec2(text_x, std::floor(row_min.y + 3.0f)),
                ImGui::ColorConvertFloat4ToU32(SC::HeaderText()), display_name);
  }
  {
    Typography::ScopedFont small_f(Typography::Role::Small);
    const std::string meta = std::format(
        "{} - {}s", creature.is_npc ? "NPC" : "Monster", creature.spawn_time);
    const float meta_y = std::floor(row_max.y - ImGui::GetTextLineHeight() - 3.0f);
    dl->AddText(ImVec2(text_x, meta_y),
                ImGui::ColorConvertFloat4ToU32(SC::MutedText()), meta.c_str());
  }
  dl->PopClipRect();
  ImGui::PopID();
}

void renderSpawnRow(const Domain::Spawn &spawn, const Context &ctx,
                    BrowseFieldAction &action) {
  ImGui::PushID("BFEntitySpawn");
  const ImVec2 row_min = ImGui::GetCursorScreenPos();
  const float avail_w = std::max(120.0f, ImGui::GetContentRegionAvail().x);
  const ImVec2 row_max(row_min.x + avail_w, row_min.y + kEntityRowH);

  if (ImGui::Selectable("##SpawnRowSel", false,
                        ImGuiSelectableFlags_AllowDoubleClick,
                        ImVec2(avail_w, kEntityRowH)) &&
      ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
    action = BrowseFieldAction{
        .kind = BrowseFieldActionKind::OpenSpawnProperties,
        .item_instance_id = spawn.getInstanceId(),
    };
  }
  const bool is_hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);
  BrowseFieldContextMenu::renderSpawnContextMenu(
      spawn,
      BrowseFieldContextMenu::EntityMenuContext{
          .tile = ctx.tile,
          .tile_pos = ctx.tile_pos,
          .client_data = ctx.client_data,
          .sprite_manager = ctx.sprite_manager,
          .brushes = ctx.brushes,
          .brush_controller = ctx.brush_controller,
          .technical_items = ctx.technical_items,
      },
      action);
  if (is_hovered && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(
        "Double-click to edit spawn properties (Right-click for options)");
    ImGui::EndTooltip();
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(row_min, row_max, true);

  const float icon_y = std::floor(row_min.y + (kEntityRowH - kEntityIconSz) * 0.5f);
  const ImVec2 icon_min(row_min.x + 4.0f, icon_y);
  const ImVec2 icon_max(icon_min.x + kEntityIconSz, icon_min.y + kEntityIconSz);
  drawIconFrame(dl, icon_min, icon_max,
                ImGui::ColorConvertFloat4ToU32(SC::BadgeBg(SC::WARNING)));
  drawCenteredGlyph(dl, icon_min, icon_max, ICON_FA_FIRE,
                    ImGui::ColorConvertFloat4ToU32(SC::WarningText()));

  const float text_x = icon_max.x + 8.0f;
  {
    Typography::ScopedFont bold_f(Typography::Role::Body,
                                  Typography::Weight::Bold);
    dl->AddText(ImVec2(text_x, std::floor(row_min.y + 3.0f)),
                ImGui::ColorConvertFloat4ToU32(SC::HeaderText()), "Spawn Point");
  }
  {
    Typography::ScopedFont small_f(Typography::Role::Small);
    const int32_t r = spawn.radius;
    const int32_t side = std::max<int32_t>(1, r * 2 + 1);
    const bool split_mode =
        ctx.map && ctx.map->getFormatProfile().usesSplitSpawns();
    const std::string meta =
        split_mode
            ? std::format("Radius: {} ({}x{}) - NPC: {}", r, side, side,
                          spawn.npc_radius)
            : std::format("Radius: {} ({}x{})", r, side, side);
    const float meta_y = std::floor(row_max.y - ImGui::GetTextLineHeight() - 3.0f);
    dl->AddText(ImVec2(text_x, meta_y),
                ImGui::ColorConvertFloat4ToU32(SC::MutedText()), meta.c_str());
  }
  dl->PopClipRect();
  ImGui::PopID();
}

void renderMarkerRow(const char *icon, const ImVec4 &icon_color,
                     const std::string &label, const std::string &tooltip,
                     const char *name_toast_subject, const std::string &name,
                     const Domain::Position &tile_pos,
                     BrowseFieldAction &action) {
  const ImVec2 row_min = ImGui::GetCursorScreenPos();
  const float avail_w = std::max(120.0f, ImGui::GetContentRegionAvail().x);
  const ImVec2 row_max(row_min.x + avail_w, row_min.y + kMarkerRowH);

  (void)ImGui::Selectable("##MarkerRowSel", false, ImGuiSelectableFlags_None,
                          ImVec2(avail_w, kMarkerRowH));
  const bool is_hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);
  BrowseFieldContextMenu::renderMarkerContextMenu(name_toast_subject, name,
                                                  tile_pos, action);
  if (is_hovered && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(tooltip.data(), tooltip.data() + tooltip.size());
    ImGui::EndTooltip();
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(row_min, row_max, true);

  const ImVec2 icon_min(row_min.x + 4.0f, row_min.y);
  const ImVec2 icon_max(row_min.x + 4.0f + kEntityIconSz, row_max.y);
  drawCenteredGlyph(dl, icon_min, icon_max, icon,
                    ImGui::ColorConvertFloat4ToU32(icon_color));

  const float text_x = icon_max.x + 8.0f;
  const float text_y =
      std::floor(row_min.y + (kMarkerRowH - ImGui::GetTextLineHeight()) * 0.5f);
  dl->AddText(ImVec2(text_x, text_y),
              ImGui::ColorConvertFloat4ToU32(SC::TextPrimary()), label.c_str());
  dl->PopClipRect();
}

} // namespace

float estimatePreferredHeight(const Context &ctx, float max_height) noexcept {
  const auto markers = collectMarkers(ctx);
  if (markers.totalCount() == 0u) {
    return std::min(kEmptyChildH, std::max(28.0f, max_height));
  }
  const float item_sp =
      ImGui::GetCurrentContext() ? ImGui::GetStyle().ItemSpacing.y : 4.0f;
  const float pad_y =
      ImGui::GetCurrentContext() ? ImGui::GetStyle().WindowPadding.y * 2.0f : 12.0f;
  const size_t entity_rows = (markers.creature ? 1u : 0u) + (markers.spawn ? 1u : 0u);
  const size_t marker_rows = markers.waypoints.size() + markers.towns.size();
  const size_t total = entity_rows + marker_rows;
  const float content_h =
      static_cast<float>(entity_rows) * kEntityRowH +
      static_cast<float>(marker_rows) * kMarkerRowH +
      static_cast<float>(total > 1u ? total - 1u : 0u) * item_sp + pad_y + 2.0f;
  return std::clamp(content_h, kEmptyChildH, std::max(kEmptyChildH, max_height));
}

void render(const Context &ctx, float child_height, BrowseFieldAction &action) {
  const auto markers = collectMarkers(ctx);
  const size_t total = markers.totalCount();

  {
    Typography::ScopedFont bold_f(Typography::Role::Body,
                                  Typography::Weight::Bold);
    ImGui::TextColored(SC::HeaderText(), "Tile Entities & Markers");
  }
  if (total > 0u) {
    ImGui::SameLine();
    Typography::ScopedFont small_f(Typography::Role::Small);
    const std::string cnt = std::format("{}", total);
    const float avail_x = ImGui::GetContentRegionAvail().x;
    const float txt_w = ImGui::CalcTextSize(cnt.c_str()).x;
    if (avail_x > txt_w) {
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail_x - txt_w);
    }
    ImGui::TextColored(SC::MutedText(), "%s", cnt.c_str());
  }

  if (ImGui::BeginChild("##BrowseFieldEntities", ImVec2(0.0f, child_height),
                        ImGuiChildFlags_Borders)) {
    if (total == 0u) {
      Typography::ScopedFont small_f(Typography::Role::Small);
      const float inner_h = ImGui::GetContentRegionAvail().y;
      const float line_h = ImGui::GetTextLineHeight();
      if (inner_h > line_h) {
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() +
                             std::floor((inner_h - line_h) * 0.5f));
      }
      ImGui::TextColored(SC::MutedText(),
                         "No creature, spawn, waypoint, or town on this tile");
    } else {
      if (markers.creature) {
        renderCreatureRow(*markers.creature, ctx, action);
      }
      if (markers.spawn) {
        renderSpawnRow(*markers.spawn, ctx, action);
      }
      for (size_t i = 0; i < markers.waypoints.size(); ++i) {
        const auto *wp = markers.waypoints[i];
        ImGui::PushID(static_cast<int>(i));
        const std::string label = std::format("Waypoint: {}", wp->name);
        const std::string tip = std::format(
            "Waypoint '{}' at ({}, {}, {}) (Right-click to copy)", wp->name,
            wp->position.x, wp->position.y, wp->position.z);
        renderMarkerRow(ICON_FA_LOCATION_DOT, SC::InfoText(), label, tip,
                        "Waypoint", wp->name, ctx.tile_pos, action);
        ImGui::PopID();
      }
      for (size_t i = 0; i < markers.towns.size(); ++i) {
        const auto *town = markers.towns[i];
        ImGui::PushID(static_cast<int>(10000u + i));
        const std::string label =
            std::format("Town Temple: {} (#{})", town->name, town->id);
        const std::string tip = std::format(
            "Town '{}' (#{}) temple at ({}, {}, {}) (Right-click to copy)",
            town->name, town->id, town->temple_position.x,
            town->temple_position.y, town->temple_position.z);
        renderMarkerRow(ICON_FA_CITY, SC::WarningText(), label, tip, "Town",
                        town->name, ctx.tile_pos, action);
        ImGui::PopID();
      }
    }
  }
  ImGui::EndChild();
}

} // namespace MapEditor::UI::BrowseFieldEntitiesSection
