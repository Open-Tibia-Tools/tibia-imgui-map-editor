#include "UI/Widgets/Properties/TileEntitiesSection.h"

#include "Core/TileIndicatorTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ImGuiTexture.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/Properties/PropertyHeaderWidget.h"
#include "UI/Widgets/Properties/TileStackContextMenu.h"
#include "UI/Widgets/Properties/TileStackVisuals.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "Utils/StackFormat.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <imgui.h>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::UI::Properties::TileEntitiesSection {

namespace {

namespace SC = SemanticColors;

constexpr float kEmptyChildH = 34.0f;
constexpr float kWellInset = 2.0f;

[[nodiscard]] float resolveIconLeftOffset(
    const TileStackViewOptions &opts) noexcept {
  return opts.always_show_entities_section
             ? 4.0f
             : (TileStackVisuals::kGripColWidth + 2.0f);
}

[[nodiscard]] bool transparentSelectable(const char *id, bool selected,
                                         ImGuiSelectableFlags flags,
                                         ImVec2 size) {
  ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_HeaderActive, IM_COL32(0, 0, 0, 0));
  const bool clicked = ImGui::Selectable(id, selected, flags, size);
  ImGui::PopStyleColor(3);
  return clicked;
}

struct CollectedMarkers {
  const Domain::Creature *monster = nullptr;
  const Domain::Creature *npc = nullptr;
  const Domain::Spawn *spawn = nullptr;
  std::vector<const Domain::ChunkedMap::Waypoint *> waypoints;
  std::vector<const Domain::ChunkedMap::Town *> towns;

  [[nodiscard]] size_t totalCount() const noexcept {
    return (monster ? 1u : 0u) + (npc ? 1u : 0u) + (spawn ? 1u : 0u) +
           waypoints.size() + towns.size();
  }
};

[[nodiscard]] CollectedMarkers collectMarkers(const TileStackRenderContext &ctx) {
  CollectedMarkers out{};
  if (ctx.tile) {
    out.monster = ctx.tile->getMonster();
    out.npc = ctx.tile->getNpc();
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

void drawCenteredGlyph(ImDrawList *dl, ImVec2 box_min, ImVec2 box_max,
                       const char *glyph, ImU32 color) {
  const ImVec2 sz = ImGui::CalcTextSize(glyph);
  dl->AddText(
      ImVec2(std::floor(box_min.x + (box_max.x - box_min.x - sz.x) * 0.5f),
             std::floor(box_min.y + (box_max.y - box_min.y - sz.y) * 0.5f)),
      color, glyph);
}

void renderCreatureRow(const Domain::Creature &creature,
                       const TileStackRenderContext &ctx,
                       const TileStackViewOptions &opts,
                       const SlotChromeColors &slot_colors,
                       TileStackAction &action) {
  ImGui::PushID(creature.is_npc ? "BFEntityNpc" : "BFEntityMonster");
  const ImVec2 row_min = ImGui::GetCursorScreenPos();
  const float avail_w = std::max(120.0f, ImGui::GetContentRegionAvail().x);
  const ImVec2 row_max(row_min.x + avail_w, row_min.y + kEntityRowH);

  const bool is_selected =
      opts.selectable_entities &&
      ctx.selected_target.kind ==
          Services::Properties::PropertyTargetKind::Creature &&
      ctx.selected_target.instance_id == creature.getInstanceId();

  if (transparentSelectable("##CreatureRowSel", is_selected,
                            ImGuiSelectableFlags_AllowDoubleClick,
                            ImVec2(avail_w, kEntityRowH))) {
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
      action = TileStackAction{
          .kind = TileStackActionKind::OpenCreatureProperties,
          .item_instance_id = creature.getInstanceId(),
      };
    } else if (opts.selectable_entities) {
      action = TileStackAction{
          .kind = TileStackActionKind::SelectCreature,
          .item_instance_id = creature.getInstanceId(),
      };
    }
  }
  const bool is_hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);
  if (opts.selectable_entities && is_hovered &&
      ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !action.hasAction()) {
    action = TileStackAction{
        .kind = TileStackActionKind::SelectCreature,
        .item_instance_id = creature.getInstanceId(),
    };
  }

  TileStackContextMenu::renderCreatureContextMenu(creature, ctx, action);
  if (is_hovered && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(
        opts.selectable_entities
            ? "Click to inspect | Double-click for full properties (Right-click for options)"
            : "Double-click to edit creature properties (Right-click for options)");
    ImGui::EndTooltip();
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(row_min, row_max, true);
  TileStackVisuals::drawRowChrome(
      dl, row_min, row_max,
      {.is_selected = is_selected, .is_hovered = is_hovered}, &slot_colors);

  const float left_x = resolveIconLeftOffset(opts);
  const float icon_y =
      std::floor(row_min.y + (kEntityRowH - kEntityIconSz) * 0.5f);
  const ImVec2 icon_min(row_min.x + left_x, icon_y);
  const ImVec2 icon_max(icon_min.x + kEntityIconSz, icon_min.y + kEntityIconSz);
  TileStackVisuals::drawRowWellChrome(dl, icon_min, icon_max, 1.0f,
                                      &slot_colors);

  bool drew_sprite = false;
  if (ctx.client_data && ctx.sprite_manager) {
    const PropertyHeaderContext hdr_ctx{
        .client_data = ctx.client_data,
        .sprite_manager = ctx.sprite_manager,
        .technical_items = ctx.technical_items,
    };
    if (const auto *tex = resolveCreatureDirectionTexture(creature, hdr_ctx,
                                                          creature.direction);
        tex && tex->isValid()) {
      const Utils::FittedRect fit = Utils::FitSpriteInSlot(
          ImVec2(icon_min.x + kWellInset, icon_min.y + kWellInset),
          ImVec2(icon_max.x - kWellInset, icon_max.y - kWellInset),
          static_cast<float>(std::max<uint32_t>(1u, tex->getWidth())),
          static_cast<float>(std::max<uint32_t>(1u, tex->getHeight())));
      UI::addImageNearest(dl, Core::TextureHandle::fromUint(tex->id()),
                          ImVec2(fit.min_x, fit.min_y),
                          ImVec2(fit.max_x, fit.max_y), ImVec2(0.0f, 0.0f),
                          ImVec2(1.0f, 1.0f), IM_COL32_WHITE);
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
    std::array<char, 48> meta_buf{};
    const std::string_view meta = MapEditor::Utils::formatToStack(
        meta_buf, "{} - {}s", creature.is_npc ? "NPC" : "Monster",
        creature.spawn_time);
    const float meta_y =
        std::floor(row_max.y - ImGui::GetTextLineHeight() - 3.0f);
    dl->AddText(ImVec2(text_x, meta_y),
                ImGui::ColorConvertFloat4ToU32(SC::MutedText()),
                meta.data(), meta.data() + meta.size());
  }
  dl->PopClipRect();
  ImGui::PopID();
}

void renderSpawnRow(const Domain::Spawn &spawn,
                    const TileStackRenderContext &ctx,
                    const TileStackViewOptions &opts,
                    const SlotChromeColors &slot_colors,
                    TileStackAction &action) {
  ImGui::PushID("BFEntitySpawn");
  const ImVec2 row_min = ImGui::GetCursorScreenPos();
  const float avail_w = std::max(120.0f, ImGui::GetContentRegionAvail().x);
  const ImVec2 row_max(row_min.x + avail_w, row_min.y + kEntityRowH);

  const bool is_selected =
      opts.selectable_entities &&
      ctx.selected_target.kind ==
          Services::Properties::PropertyTargetKind::Spawn &&
      ctx.selected_target.instance_id == spawn.getInstanceId();

  if (transparentSelectable("##SpawnRowSel", is_selected,
                            ImGuiSelectableFlags_AllowDoubleClick,
                            ImVec2(avail_w, kEntityRowH))) {
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
      action = TileStackAction{
          .kind = TileStackActionKind::OpenSpawnProperties,
          .item_instance_id = spawn.getInstanceId(),
      };
    } else if (opts.selectable_entities) {
      action = TileStackAction{
          .kind = TileStackActionKind::SelectSpawn,
          .item_instance_id = spawn.getInstanceId(),
      };
    }
  }
  const bool is_hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);
  if (opts.selectable_entities && is_hovered &&
      ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !action.hasAction()) {
    action = TileStackAction{
        .kind = TileStackActionKind::SelectSpawn,
        .item_instance_id = spawn.getInstanceId(),
    };
  }

  TileStackContextMenu::renderSpawnContextMenu(spawn, ctx, action);
  if (is_hovered && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(
        opts.selectable_entities
            ? "Click to inspect | Double-click for full properties (Right-click for options)"
            : "Double-click to edit spawn properties (Right-click for options)");
    ImGui::EndTooltip();
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(row_min, row_max, true);
  TileStackVisuals::drawRowChrome(
      dl, row_min, row_max,
      {.is_selected = is_selected, .is_hovered = is_hovered}, &slot_colors);

  const float left_x = resolveIconLeftOffset(opts);
  const float icon_y =
      std::floor(row_min.y + (kEntityRowH - kEntityIconSz) * 0.5f);
  const ImVec2 icon_min(row_min.x + left_x, icon_y);
  const ImVec2 icon_max(icon_min.x + kEntityIconSz, icon_min.y + kEntityIconSz);
  TileStackVisuals::drawRowWellChrome(dl, icon_min, icon_max, 1.0f,
                                      &slot_colors);
  const bool split_mode =
      ctx.map && ctx.map->getFormatProfile().usesSplitSpawns();
  const bool npc_only = split_mode && spawn.isNpcOnly();
  const bool monster_only = split_mode && spawn.isMonsterOnly();
  const Core::TileIndicatorType spawn_ind =
      npc_only ? Core::TileIndicatorType::NpcSpawn
               : Core::TileIndicatorType::Spawn;
  const char *spawn_title = npc_only       ? "NPC Spawn Point"
                            : monster_only ? "Monster Spawn Point"
                                           : "Spawn Point";

  UI::drawTileIndicator(
      dl, spawn_ind,
      ImVec2(icon_min.x + kWellInset, icon_min.y + kWellInset),
      ImVec2(icon_max.x - kWellInset, icon_max.y - kWellInset));

  const float text_x = icon_max.x + 8.0f;
  {
    Typography::ScopedFont bold_f(Typography::Role::Body,
                                  Typography::Weight::Bold);
    dl->AddText(ImVec2(text_x, std::floor(row_min.y + 3.0f)),
                ImGui::ColorConvertFloat4ToU32(SC::HeaderText()), spawn_title);
  }
  {
    Typography::ScopedFont small_f(Typography::Role::Small);
    const int32_t r = npc_only ? spawn.effectiveRadius(true, true)
                               : spawn.effectiveRadius(false, split_mode);
    const int32_t side = std::max<int32_t>(1, r * 2 + 1);
    const bool show_split_npc = split_mode && spawn.hasMonsters() &&
                                spawn.hasNpcs() && spawn.npc_radius != 0 &&
                                spawn.npc_radius != spawn.radius;
    std::array<char, 64> meta_buf{};
    const std::string_view meta =
        show_split_npc
            ? MapEditor::Utils::formatToStack(
                  meta_buf, "Radius: {} ({}x{}) | NPC r={}", r, side, side,
                  spawn.npc_radius)
            : MapEditor::Utils::formatToStack(meta_buf, "Radius: {} ({}x{})", r,
                                              side, side);
    const float meta_y =
        std::floor(row_max.y - ImGui::GetTextLineHeight() - 3.0f);
    dl->AddText(ImVec2(text_x, meta_y),
                ImGui::ColorConvertFloat4ToU32(SC::MutedText()),
                meta.data(), meta.data() + meta.size());
  }
  dl->PopClipRect();
  ImGui::PopID();
}

void renderMarkerRow(Core::TileIndicatorType indicator,
                     std::string_view title, std::string_view sublabel,
                     std::string_view tooltip,
                     const char *name_status_subject,
                     const std::string &copy_name,
                     const Domain::Position &tile_pos,
                     const TileStackViewOptions &opts,
                     const SlotChromeColors &slot_colors,
                     TileStackAction &action) {
  const ImVec2 row_min = ImGui::GetCursorScreenPos();
  const float avail_w = std::max(120.0f, ImGui::GetContentRegionAvail().x);
  const ImVec2 row_max(row_min.x + avail_w, row_min.y + kMarkerRowH);

  (void)transparentSelectable("##MarkerRowSel", false, ImGuiSelectableFlags_None,
                              ImVec2(avail_w, kMarkerRowH));
  const bool is_hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);
  TileStackContextMenu::renderMarkerContextMenu(name_status_subject, copy_name,
                                                tile_pos, action);
  if (is_hovered && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(tooltip.data(), tooltip.data() + tooltip.size());
    ImGui::EndTooltip();
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(row_min, row_max, true);
  TileStackVisuals::drawRowChrome(
      dl, row_min, row_max, {.is_selected = false, .is_hovered = is_hovered},
      &slot_colors);

  const float left_x = resolveIconLeftOffset(opts);
  const float icon_y =
      std::floor(row_min.y + (kMarkerRowH - kMarkerIconSz) * 0.5f);
  const ImVec2 icon_min(row_min.x + left_x, icon_y);
  const ImVec2 icon_max(icon_min.x + kMarkerIconSz, icon_min.y + kMarkerIconSz);
  TileStackVisuals::drawRowWellChrome(dl, icon_min, icon_max, 1.0f,
                                      &slot_colors);
  UI::drawTileIndicator(
      dl, indicator, ImVec2(icon_min.x + kWellInset, icon_min.y + kWellInset),
      ImVec2(icon_max.x - kWellInset, icon_max.y - kWellInset));

  const float text_x = icon_max.x + 8.0f;
  {
    Typography::ScopedFont bold_f(Typography::Role::Body,
                                  Typography::Weight::Bold);
    dl->AddText(ImVec2(text_x, std::floor(row_min.y + 3.0f)),
                ImGui::ColorConvertFloat4ToU32(SC::HeaderText()),
                title.data(), title.data() + title.size());
  }
  {
    Typography::ScopedFont small_f(Typography::Role::Small);
    const float sub_y =
        std::floor(row_max.y - ImGui::GetTextLineHeight() - 3.0f);
    dl->AddText(ImVec2(text_x, sub_y),
                ImGui::ColorConvertFloat4ToU32(SC::MutedText()),
                sublabel.data(), sublabel.data() + sublabel.size());
  }
  dl->PopClipRect();
}

void renderMarkerRowsList(const CollectedMarkers &markers,
                          const TileStackRenderContext &ctx,
                          const TileStackViewOptions &opts,
                          TileStackAction &action) {
  const SlotChromeColors slot_colors = resolveSlotChromeColors();
  if (markers.monster) {
    renderCreatureRow(*markers.monster, ctx, opts, slot_colors, action);
  }
  if (markers.npc) {
    renderCreatureRow(*markers.npc, ctx, opts, slot_colors, action);
  }
  if (markers.spawn) {
    renderSpawnRow(*markers.spawn, ctx, opts, slot_colors, action);
  }
  for (size_t i = 0; i < markers.waypoints.size(); ++i) {
    const auto *wp = markers.waypoints[i];
    ImGui::PushID(static_cast<int>(i));
    std::array<char, 192> tip_buf{};
    const std::string_view tip = MapEditor::Utils::formatToStack(
        tip_buf, "Waypoint '{}' at ({}, {}, {}) (Right-click to copy)",
        wp->name, wp->position.x, wp->position.y, wp->position.z);
    renderMarkerRow(Core::TileIndicatorType::Waypoint, wp->name, "Waypoint",
                    tip, "Waypoint", wp->name, ctx.tile_pos, opts, slot_colors,
                    action);
    ImGui::PopID();
  }
  for (size_t i = 0; i < markers.towns.size(); ++i) {
    const auto *town = markers.towns[i];
    ImGui::PushID(static_cast<int>(10000u + i));
    std::array<char, 128> title_buf{};
    const std::string_view title = MapEditor::Utils::formatToStack(
        title_buf, "{} (#{})", town->name, town->id);
    std::array<char, 192> tip_buf{};
    const std::string_view tip = MapEditor::Utils::formatToStack(
        tip_buf, "Town '{}' (#{}) temple at ({}, {}, {}) (Right-click to copy)",
        town->name, town->id, town->temple_position.x, town->temple_position.y,
        town->temple_position.z);
    renderMarkerRow(Core::TileIndicatorType::TownTemple, title, "Town Temple",
                    tip, "Town", town->name, ctx.tile_pos, opts, slot_colors,
                    action);
    ImGui::PopID();
  }
}

} // namespace

bool hasAny(const TileStackRenderContext &ctx) noexcept {
  if (ctx.tile && (ctx.tile->hasCreature() || ctx.tile->hasSpawn())) {
    return true;
  }
  if (ctx.map && ctx.tile_pos.isValid()) {
    for (const auto &wp : ctx.map->getWaypoints()) {
      if (wp.position == ctx.tile_pos) return true;
    }
    for (const auto &town : ctx.map->getTowns()) {
      if (town.temple_position == ctx.tile_pos) return true;
    }
  }
  return false;
}

float estimatePreferredHeight(const TileStackRenderContext &ctx,
                              float max_height) noexcept {
  const auto markers = collectMarkers(ctx);
  if (markers.totalCount() == 0u) {
    return std::min(kEmptyChildH, std::max(28.0f, max_height));
  }
  const float item_sp =
      ImGui::GetCurrentContext() ? ImGui::GetStyle().ItemSpacing.y : 4.0f;
  const float pad_y = ImGui::GetCurrentContext()
                          ? ImGui::GetStyle().WindowPadding.y * 2.0f
                          : 12.0f;
  const size_t entity_rows = (markers.monster ? 1u : 0u) +
                             (markers.npc ? 1u : 0u) +
                             (markers.spawn ? 1u : 0u);
  const size_t marker_rows = markers.waypoints.size() + markers.towns.size();
  const size_t total = entity_rows + marker_rows;
  const float content_h =
      static_cast<float>(entity_rows) * kEntityRowH +
      static_cast<float>(marker_rows) * kMarkerRowH +
      static_cast<float>(total > 1u ? total - 1u : 0u) * item_sp + pad_y + 2.0f;
  return std::clamp(content_h, kEmptyChildH, std::max(kEmptyChildH, max_height));
}

void renderSection(const TileStackRenderContext &ctx,
                   const TileStackViewOptions &opts, float child_height,
                   TileStackAction &action) {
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
    std::array<char, 24> cnt_buf{};
    const std::string_view cnt =
        MapEditor::Utils::formatToStack(cnt_buf, "{}", total);
    const float avail_x = ImGui::GetContentRegionAvail().x;
    const float txt_w =
        ImGui::CalcTextSize(cnt.data(), cnt.data() + cnt.size()).x;
    if (avail_x > txt_w) {
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail_x - txt_w);
    }
    ImGui::PushStyleColor(ImGuiCol_Text, SC::MutedText());
    ImGui::TextUnformatted(cnt.data(), cnt.data() + cnt.size());
    ImGui::PopStyleColor();
  }

  const char *child_id =
      opts.entities_child_id ? opts.entities_child_id : "##BrowseFieldEntities";
  if (ImGui::BeginChild(child_id, ImVec2(0.0f, child_height),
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
      renderMarkerRowsList(markers, ctx, opts, action);
    }
  }
  ImGui::EndChild();
}

void renderInlineRows(const TileStackRenderContext &ctx,
                      const TileStackViewOptions &opts,
                      TileStackAction &action) {
  const auto markers = collectMarkers(ctx);
  if (markers.totalCount() == 0u) {
    return;
  }
  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();
  renderMarkerRowsList(markers, ctx, opts, action);
}

} // namespace MapEditor::UI::Properties::TileEntitiesSection
