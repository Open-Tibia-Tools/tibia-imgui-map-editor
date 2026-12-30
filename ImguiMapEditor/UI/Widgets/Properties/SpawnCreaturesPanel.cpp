#include "UI/Widgets/Properties/SpawnCreaturesPanel.h"

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/Tile.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/EntityBrushResolver.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Map/MapContextMenuHelpers.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Utils/ImGuiTexture.h"
#include "UI/Utils/MenuIconWidgets.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Widgets/Properties/PropertyHeaderWidget.h"
#include "Utils/StackFormat.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <imgui.h>
#include <string_view>

namespace MapEditor::UI::Properties {

namespace {

constexpr float kCreatureRowHeight = 36.0f;
constexpr float kCreatureRowIconSize = 24.0f;

struct CreatureRowRenderContext {
  const SpawnCreaturesPanelContext *panel = nullptr;
  const PropertyHeaderContext *header = nullptr;
  const SlotChromeColors *slot_colors = nullptr;
  PropertyCommitMode commit_mode = PropertyCommitMode::Buffered;
  int32_t min_spawn_time = Config::Spawn::MIN_SPAWN_TIME;
  bool live_mode = false;
  float spacing = 0.0f;
  float frame_h = 0.0f;
  float suffix_w = 0.0f;
};

[[nodiscard]] int32_t
resolveMinSpawnTime(const SpawnCreaturesPanelContext &ctx) {
  if (!ctx.map) {
    return Config::Spawn::MIN_SPAWN_TIME;
  }
  return std::max<int32_t>(
      1, Domain::resolveFormatRules(ctx.map->getFormatProfile())
             .min_spawn_time_sec);
}

[[nodiscard]] Utils::MenuVisualIcon resolveCreatureBrushMenuIcon(
    const std::optional<Brushes::ResolvedBrushSelection> &sel,
    const SpawnCreaturesPanelContext &ctx) {
  if (sel.has_value() && sel->brush && ctx.client_data && ctx.sprite_manager) {
    const auto preview = Utils::ResolveBrushPreview(
        sel->brush, ctx.client_data, ctx.sprite_manager, false, 0);
    if (preview.texture && preview.texture->isValid()) {
      return Utils::MenuVisualIcon::fromTexture(
          Core::TextureHandle::fromUint(preview.texture->id()),
          static_cast<float>(std::max<uint32_t>(1u, preview.texture->getWidth())),
          static_cast<float>(
              std::max<uint32_t>(1u, preview.texture->getHeight())),
          ICON_FA_DRAGON);
    }
  }
  return Utils::MenuVisualIcon::fromGlyph(ICON_FA_DRAGON);
}

void renderCreatureRowContextMenu(
    Services::Properties::SpawnCreatureTimeEntry &entry, bool live_mode,
    const SpawnCreaturesPanelContext &ctx, SpawnCreaturesPanelResult &res) {
  if (!ImGui::BeginPopupContextItem("##SpawnCreatureRowCtx")) {
    return;
  }

  const bool can_edit_props =
      !entry.marked_for_delete && entry.pos.isValid() && entry.instance_id != 0u;
  if (Utils::menuItemWithIcon(
          "Properties...", Utils::MenuVisualIcon::fromGlyph(ICON_FA_SLIDERS),
          nullptr, false, can_edit_props) &&
      can_edit_props) {
    res.open_creature_properties = Services::Properties::PropertyTarget{
        .kind = Services::Properties::PropertyTargetKind::Creature,
        .pos = entry.pos,
        .instance_id = entry.instance_id,
    };
  }
  if (!can_edit_props && entry.marked_for_delete) {
    setPropertyTooltipOnHover("Restore creature before editing properties",
                              ImGuiHoveredFlags_AllowWhenDisabled);
  }

  if (Utils::menuItemWithIcon(
          "Center on Map",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_LOCATION_CROSSHAIRS),
          nullptr, false, entry.pos.isValid()) &&
      entry.pos.isValid()) {
    res.jump_to_pos = entry.pos;
  }

  std::optional<Brushes::ResolvedBrushSelection> brush_sel;
  if (ctx.map && ctx.brushes) {
    if (const Domain::Tile *tile = ctx.map->getTile(entry.pos)) {
      const Domain::Creature *cr =
          tile->findCreatureByInstanceId(entry.instance_id);
      if (!cr) cr = tile->getCreatureByKind(entry.is_npc);
      if (cr) {
        brush_sel = Services::Properties::EntityBrushResolver::
            resolveCreatureBrushSelection(*tile, *cr, ctx.brushes,
                                          ctx.brush_controller);
      }
    }
  }
  const auto brush_icon = resolveCreatureBrushMenuIcon(brush_sel, ctx);
  if (Utils::menuItemWithIcon("Select Creature Brush", brush_icon, nullptr,
                              false, brush_sel.has_value()) &&
      brush_sel.has_value()) {
    res.context_action =
        ContextActions::SelectBrushCandidateAction{.selection = *brush_sel};
  }
  if (!brush_sel.has_value()) {
    setPropertyTooltipOnHover("No matching creature brush registered",
                              ImGuiHoveredFlags_AllowWhenDisabled);
  }

  ImGui::Separator();

  const bool has_name = !entry.name.empty();
  if (Utils::menuItemWithIcon(
          "Copy Name", Utils::MenuVisualIcon::fromGlyph(ICON_FA_FILE_LINES),
          nullptr, false, has_name) &&
      has_name) {
    res.context_action = ContextActions::CopyTextAction{
        .text = entry.name,
        .status_message = "Creature name copied to clipboard!",
    };
  }
  if (Utils::menuItemWithIcon(
          "Copy Position",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_LOCATION_DOT), nullptr,
          false, entry.pos.isValid()) &&
      entry.pos.isValid()) {
    res.context_action = ContextActions::CopyTextAction{
        .text = formatCopyPosition(entry.pos),
        .status_message = "Position copied to clipboard!",
    };
  }

  ImGui::Separator();

  if (live_mode) {
    const bool can_delete = entry.pos.isValid() && entry.instance_id != 0u;
    if (Utils::menuItemWithIcon(
            "Delete Creature", Utils::MenuVisualIcon::fromGlyph(ICON_FA_TRASH),
            nullptr, false, can_delete) &&
        can_delete) {
      res.delete_creature_target = Services::Properties::PropertyTarget{
          .kind = Services::Properties::PropertyTargetKind::Creature,
          .pos = entry.pos,
          .instance_id = entry.instance_id,
      };
    }
  } else if (entry.marked_for_delete) {
    if (Utils::menuItemWithIcon(
            "Restore Creature",
            Utils::MenuVisualIcon::fromGlyph(ICON_FA_ROTATE_LEFT))) {
      entry.marked_for_delete = false;
      res.changed = true;
    }
  } else {
    if (Utils::menuItemWithIcon(
            "Mark for Deletion",
            Utils::MenuVisualIcon::fromGlyph(ICON_FA_TRASH))) {
      entry.marked_for_delete = true;
      res.changed = true;
    }
  }

  ImGui::EndPopup();
}

void drawCreatureRowThumbnail(
    ImDrawList *dl, const Services::Properties::SpawnCreatureTimeEntry &entry,
    ImVec2 icon_min, ImVec2 icon_max, const PropertyHeaderContext &hdr_ctx,
    const SpawnCreaturesPanelContext &ctx,
    const SlotChromeColors &slot_colors) {
  namespace SC = SemanticColors;
  const float alpha = entry.marked_for_delete ? 0.40f : 1.0f;
  const ImU32 tint =
      IM_COL32(255, 255, 255, static_cast<int>(std::lround(alpha * 255.0f)));

  drawSpriteSlotChrome(dl, icon_min, icon_max,
                       {.rounding = 2.0f, .alpha_scale = alpha}, &slot_colors);

  bool drew_sprite = false;
  if (ctx.client_data && ctx.sprite_manager) {
    const Rendering::Texture *tex = nullptr;
    if (ctx.map) {
      if (const Domain::Tile *tile = ctx.map->getTile(entry.pos)) {
        const Domain::Creature *cr =
            tile->findCreatureByInstanceId(entry.instance_id);
        if (!cr) cr = tile->getCreatureByKind(entry.is_npc);
        if (cr) {
          tex = resolveCreatureDirectionTexture(*cr, hdr_ctx, cr->direction);
        }
      }
    }
    if (!tex) {
      tex = Utils::GetCreaturePreview(
                *ctx.client_data, *ctx.sprite_manager, entry.name,
                {.kind = entry.is_npc ? Utils::CreaturePreviewKind::Npc
                                      : Utils::CreaturePreviewKind::Monster,
                 .animate = false,
                 .elapsed_ms = 0})
                .texture;
    }
    if (tex && tex->isValid()) {
      const Utils::FittedRect fit = Utils::FitSpriteInSlot(
          ImVec2(icon_min.x + 1.0f, icon_min.y + 1.0f),
          ImVec2(icon_max.x - 1.0f, icon_max.y - 1.0f),
          static_cast<float>(std::max<uint32_t>(1u, tex->getWidth())),
          static_cast<float>(std::max<uint32_t>(1u, tex->getHeight())));
      UI::addImageNearest(
          dl, Core::TextureHandle::fromUint(tex->id()),
          ImVec2(fit.min_x, fit.min_y), ImVec2(fit.max_x, fit.max_y),
          ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), tint);
      drew_sprite = true;
    }
  }
  if (!drew_sprite) {
    const char *glyph = entry.is_npc ? ICON_FA_USER : ICON_FA_DRAGON;
    const ImVec2 gsz = ImGui::CalcTextSize(glyph);
    ImVec4 col = entry.is_npc ? SC::InfoText() : SC::DangerText();
    col.w *= alpha;
    dl->AddText(
        ImVec2(std::floor(icon_min.x + (icon_max.x - icon_min.x - gsz.x) * 0.5f),
               std::floor(icon_min.y + (icon_max.y - icon_min.y - gsz.y) * 0.5f)),
        ImGui::ColorConvertFloat4ToU32(col), glyph);
  }
}

void renderSpawnCreaturesHeader(size_t total_count, size_t delete_count) {
  namespace SC = SemanticColors;
  {
    Typography::ScopedFont title_font(Typography::Role::Body,
                                      Typography::Weight::Bold);
    std::array<char, 48> hdr_buf{};
    const std::string_view header = MapEditor::Utils::formatToStack(
        hdr_buf, "Creatures in Spawn ({})", total_count);
    ImGui::PushStyleColor(ImGuiCol_Text, SC::HeaderText());
    ImGui::TextUnformatted(header.data(), header.data() + header.size());
    ImGui::PopStyleColor();
  }
  if (delete_count > 0u) {
    ImGui::SameLine();
    Typography::ScopedFont small_font(Typography::Role::Small);
    std::array<char, 32> badge_buf{};
    const std::string_view badge = MapEditor::Utils::formatToStack(
        badge_buf, "[{} to delete]", delete_count);
    const float avail_x = ImGui::GetContentRegionAvail().x;
    const float txt_w =
        ImGui::CalcTextSize(badge.data(), badge.data() + badge.size()).x;
    if (avail_x > txt_w) {
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail_x - txt_w);
    }
    ImGui::PushStyleColor(ImGuiCol_Text, SC::DangerText());
    ImGui::TextUnformatted(badge.data(), badge.data() + badge.size());
    ImGui::PopStyleColor();
  }
  ImGui::Separator();
}

void renderBatchSpawnTimeBar(Services::Properties::SpawnPropertyEdit &edit,
                             int32_t &batch_spawn_time, int32_t min_spawn_time,
                             size_t active_count, bool live_mode,
                             const SpawnCreaturesPanelContext &ctx,
                             SpawnCreaturesPanelResult &res) {
  const bool has_creatures = !edit.creature_edits.empty();
  const bool can_batch = active_count > 0u;
  const float sp = ImGui::GetStyle().ItemSpacing.x;
  const float batch_avail_w = ImGui::GetContentRegionAvail().x;
  const float batch_input_w = ctx.compact_layout ? 88.0f : 104.0f;
  const float batch_btn_min_w =
      ImGui::CalcTextSize("Change all spawn time").x +
      ImGui::GetStyle().FramePadding.x * 2.0f + 4.0f;
  const bool wrap_batch_btn =
      ctx.compact_layout && (batch_avail_w < batch_input_w + sp + batch_btn_min_w);

  std::array<char, 64> batch_tip_buf{};
  const std::string_view batch_tip = MapEditor::Utils::formatToStack(
      batch_tip_buf, "Batch respawn time in seconds ({}-{})", min_spawn_time,
      Config::Spawn::MAX_SPAWN_TIME);
  (void)inputIntRange(
      "##BatchSpawnTime", batch_spawn_time, min_spawn_time,
      Config::Spawn::MAX_SPAWN_TIME, PropertyCommitMode::Buffered,
      {.step = 5,
       .step_fast = 60,
       .width = wrap_batch_btn ? 0.0f : batch_input_w,
       .tooltip = batch_tip.data()});

  if (!wrap_batch_btn) {
    ImGui::SameLine(0.0f, sp);
  }
  if (!can_batch) {
    ImGui::BeginDisabled(true);
  }
  if (ImGui::Button("Change all spawn time", ImVec2(-FLT_MIN, 0.0f))) {
    const int32_t clamped = std::clamp<int32_t>(
        batch_spawn_time, min_spawn_time, Config::Spawn::MAX_SPAWN_TIME);
    batch_spawn_time = clamped;
    bool any_changed = false;
    for (auto &entry : edit.creature_edits) {
      if (entry.marked_for_delete) {
        continue;
      }
      if (entry.spawn_time != clamped) {
        entry.spawn_time = clamped;
        any_changed = true;
      }
    }
    if (any_changed) {
      res.changed = true;
      if (live_mode) {
        res.committed = true;
      }
    }
  }
  if (!can_batch) {
    ImGui::EndDisabled();
  }
  setPropertyTooltipOnHover(
      can_batch
          ? "Set this spawn time on all non-deleted creatures in this spawn"
          : (has_creatures ? "All creatures are marked for deletion"
                           : "No creatures inside this spawn radius"),
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::Separator();
}

void drawCreatureRowDetails(
    ImDrawList *dl, const Services::Properties::SpawnCreatureTimeEntry &entry,
    ImVec2 row_min, ImVec2 click_max, bool is_marked,
    const CreatureRowRenderContext &row_ctx) {
  namespace SC = SemanticColors;
  dl->PushClipRect(row_min, click_max, true);

  if (is_marked) {
    dl->AddRectFilled(
        ImVec2(row_min.x, row_min.y + 2.0f),
        ImVec2(row_min.x + 3.0f, click_max.y - 2.0f),
        ImGui::ColorConvertFloat4ToU32(SC::DANGER), 1.0f);
  } else if (!row_ctx.live_mode && entry.spawn_time != entry.original_spawn_time) {
    dl->AddRectFilled(
        ImVec2(row_min.x, row_min.y + 3.0f),
        ImVec2(row_min.x + 2.5f, click_max.y - 3.0f),
        ImGui::ColorConvertFloat4ToU32(SC::INFO), 1.0f);
  }

  const float icon_y =
      std::floor(row_min.y + (kCreatureRowHeight - kCreatureRowIconSize) * 0.5f);
  const ImVec2 icon_min(row_min.x + 6.0f, icon_y);
  const ImVec2 icon_max(icon_min.x + kCreatureRowIconSize,
                        icon_min.y + kCreatureRowIconSize);
  drawCreatureRowThumbnail(dl, entry, icon_min, icon_max, *row_ctx.header,
                           *row_ctx.panel, *row_ctx.slot_colors);

  const float text_x = icon_max.x + 7.0f;
  const char *display_name =
      entry.name.empty() ? "Unnamed Creature" : entry.name.c_str();
  {
    Typography::ScopedFont bold_f(Typography::Role::Body,
                                  Typography::Weight::Bold);
    const float name_y = std::floor(row_min.y + 2.0f);
    ImVec4 name_col = is_marked ? SC::DangerText() : SC::HeaderText();
    if (is_marked) {
      name_col.w *= 0.85f;
    }
    const ImU32 name_u32 = ImGui::ColorConvertFloat4ToU32(name_col);
    dl->AddText(ImVec2(text_x, name_y), name_u32, display_name);
    if (is_marked) {
      const ImVec2 name_sz = ImGui::CalcTextSize(display_name);
      const float mid_y = std::floor(name_y + name_sz.y * 0.52f);
      const float strike_end =
          std::min(text_x + name_sz.x, click_max.x - 4.0f);
      if (strike_end > text_x) {
        dl->AddLine(ImVec2(text_x, mid_y), ImVec2(strike_end, mid_y), name_u32,
                    1.25f);
      }
    }
  }
  {
    Typography::ScopedFont small_f(Typography::Role::Small);
    std::array<char, 64> meta_buf{};
    const std::string_view meta =
        is_marked
            ? MapEditor::Utils::formatToStack(
                  meta_buf, "({}, {}){} - Delete on OK", entry.pos.x,
                  entry.pos.y, entry.is_npc ? " - NPC" : "")
            : MapEditor::Utils::formatToStack(
                  meta_buf, "({}, {}){}", entry.pos.x, entry.pos.y,
                  entry.is_npc ? " - NPC" : "");
    const float meta_y =
        std::floor(click_max.y - ImGui::GetTextLineHeight() - 2.0f);
    dl->AddText(ImVec2(text_x, meta_y),
                ImGui::ColorConvertFloat4ToU32(
                    is_marked ? SC::DangerText() : SC::MutedText()),
                meta.data(), meta.data() + meta.size());
  }
  dl->PopClipRect();
}

void renderCreatureRowSummary(
    Services::Properties::SpawnCreatureTimeEntry &entry, float click_w,
    float avail_w, const CreatureRowRenderContext &row_ctx,
    SpawnCreaturesPanelResult &res) {
  namespace SC = SemanticColors;
  const bool is_marked = !row_ctx.live_mode && entry.marked_for_delete;
  const ImVec2 row_min = ImGui::GetCursorScreenPos();
  const ImVec2 click_max(row_min.x + click_w, row_min.y + kCreatureRowHeight);
  const ImVec2 full_max(row_min.x + avail_w, row_min.y + kCreatureRowHeight);

  ImDrawList *dl = ImGui::GetWindowDrawList();
  if (is_marked) {
    const float tint_alpha = SC::IsLightTheme() ? 0.14f : 0.18f;
    dl->AddRectFilled(
        row_min, full_max,
        ImGui::ColorConvertFloat4ToU32(SC::FieldTint(SC::DANGER, tint_alpha)),
        3.0f);
  }

  if (ImGui::Selectable("##CreatureJumpRow", false, ImGuiSelectableFlags_None,
                        ImVec2(click_w, kCreatureRowHeight))) {
    res.jump_to_pos = entry.pos;
  }
  renderCreatureRowContextMenu(entry, row_ctx.live_mode, *row_ctx.panel, res);

  if (isLastItemHoveredByMouse()) {
    std::array<char, 96> tip_buf{};
    const std::string_view jump_tip = MapEditor::Utils::formatToStack(
        tip_buf,
        "Click to center map on ({}, {}, {}) | Right-click for options",
        entry.pos.x, entry.pos.y, entry.pos.z);
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(jump_tip.data(), jump_tip.data() + jump_tip.size());
    ImGui::EndTooltip();
  }

  drawCreatureRowDetails(dl, entry, row_min, click_max, is_marked, row_ctx);
}

[[nodiscard]] bool renderDangerTrashButton(const char *tooltip, bool disabled) {
  namespace SC = SemanticColors;
  if (!disabled) {
    ImGui::PushStyleColor(ImGuiCol_Text, SC::DangerText());
  }
  const bool clicked = Utils::RenderSquareIconButton(
      "DelCr", ICON_FA_TRASH, nullptr, false, disabled, SC::DANGER);
  if (!disabled) {
    ImGui::PopStyleColor(1);
  }
  Utils::SetTooltipOnHover(tooltip, ImGuiHoveredFlags_AllowWhenDisabled);
  return clicked;
}

void renderCreatureRowControls(
    Services::Properties::SpawnCreatureTimeEntry &entry, float entry_time_w,
    int32_t entry_step, bool compact_no_step,
    const CreatureRowRenderContext &row_ctx, SpawnCreaturesPanelResult &res) {
  namespace SC = SemanticColors;
  const bool is_marked = !row_ctx.live_mode && entry.marked_for_delete;
  const float y_off =
      std::max(0.0f, std::floor((kCreatureRowHeight - row_ctx.frame_h) * 0.5f));

  ImGui::BeginGroup();
  if (y_off > 0.0f) {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(row_ctx.spacing, 0.0f));
    ImGui::Dummy(ImVec2(0.0f, y_off));
    ImGui::PopStyleVar(1);
  }
  std::array<char, 64> row_tip_buf{};
  const std::string_view row_tip = MapEditor::Utils::formatToStack(
      row_tip_buf, "Spawn time in seconds ({}-{})", row_ctx.min_spawn_time,
      Config::Spawn::MAX_SPAWN_TIME);
  const auto field = inputIntRange(
      "##EntrySpawnTime", entry.spawn_time, row_ctx.min_spawn_time,
      Config::Spawn::MAX_SPAWN_TIME, row_ctx.commit_mode,
      {.step = entry_step,
       .step_fast = compact_no_step ? 0 : 60,
       .width = entry_time_w,
       .tooltip = is_marked ? "Creature is marked for deletion on OK"
                            : row_tip.data(),
       .disabled = is_marked});
  if (!is_marked) {
    res.changed |= field.changed;
    res.committed |= field.committed;
  }

  ImGui::SameLine(0.0f, 3.0f);
  ImGui::AlignTextToFramePadding();
  ImGui::TextColored(SC::MutedText(), "s");

  ImGui::SameLine(0.0f, row_ctx.spacing);
  if (row_ctx.live_mode) {
    const bool can_delete = entry.pos.isValid() && entry.instance_id != 0u;
    if (renderDangerTrashButton("Delete creature", !can_delete)) {
      res.delete_creature_target = Services::Properties::PropertyTarget{
          .kind = Services::Properties::PropertyTargetKind::Creature,
          .pos = entry.pos,
          .instance_id = entry.instance_id,
      };
    }
  } else if (entry.marked_for_delete) {
    if (Utils::RenderSquareIconButton("UndoDelCr", ICON_FA_ROTATE_LEFT,
                                      "Restore creature", true, false,
                                      SC::WARNING)) {
      entry.marked_for_delete = false;
      res.changed = true;
    }
  } else {
    if (renderDangerTrashButton("Mark creature for deletion (applied on OK)",
                                false)) {
      entry.marked_for_delete = true;
      res.changed = true;
    }
  }
  ImGui::EndGroup();
}

void renderCreatureRow(size_t index,
                       Services::Properties::SpawnCreatureTimeEntry &entry,
                       const CreatureRowRenderContext &row_ctx,
                       SpawnCreaturesPanelResult &res) {
  ImGui::PushID(static_cast<int>(index));

  const float avail_w = ImGui::GetContentRegionAvail().x;
  const bool compact = row_ctx.panel->compact_layout;
  const bool compact_no_step = compact && (avail_w < 250.0f);
  const float entry_time_w =
      compact_no_step ? 52.0f : (compact ? 88.0f : 96.0f);
  const int32_t entry_step = compact_no_step ? 0 : 5;
  const float right_ctrl_w =
      entry_time_w + row_ctx.suffix_w + row_ctx.spacing + row_ctx.frame_h;
  const float click_w = std::max(84.0f, avail_w - right_ctrl_w - row_ctx.spacing);

  renderCreatureRowSummary(entry, click_w, avail_w, row_ctx, res);
  ImGui::SameLine(0.0f, row_ctx.spacing);
  renderCreatureRowControls(entry, entry_time_w, entry_step, compact_no_step,
                            row_ctx, res);

  ImGui::PopID();
}

} // namespace

SpawnCreaturesPanelResult renderSpawnCreaturesPanel(
    Services::Properties::SpawnPropertyEdit &edit, int32_t &batch_spawn_time,
    PropertyCommitMode commit_mode, const SpawnCreaturesPanelContext &ctx) {
  namespace SC = SemanticColors;
  Typography::ScopedFont body_font(Typography::Role::Body);
  SpawnCreaturesPanelResult res{};
  ImGui::PushID(ctx.id_scope ? ctx.id_scope : "SpawnCreaturesPanel");

  const bool live_mode = (commit_mode == PropertyCommitMode::CommitOnDeactivate);
  size_t delete_count = 0u;
  if (!live_mode) {
    for (const auto &entry : edit.creature_edits) {
      if (entry.marked_for_delete) {
        ++delete_count;
      }
    }
  }
  const size_t active_count = edit.creature_edits.size() - delete_count;
  const int32_t min_spawn_time = resolveMinSpawnTime(ctx);

  renderSpawnCreaturesHeader(edit.creature_edits.size(), delete_count);
  renderBatchSpawnTimeBar(edit, batch_spawn_time, min_spawn_time, active_count,
                          live_mode, ctx, res);

  const float scroll_h =
      ctx.compact_layout ? std::max(120.0f, ImGui::GetContentRegionAvail().y)
                         : 0.0f;
  if (ImGui::BeginChild("##SpawnCreaturesScroll", ImVec2(0.0f, scroll_h),
                        ImGuiChildFlags_None)) {
    if (edit.creature_edits.empty()) {
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::Spacing();
      ImGui::TextColored(SC::MutedText(),
                         "No creatures inside this spawn radius");
    } else {
      if (ctx.sprite_manager) {
        ctx.sprite_manager->getUiSpriteFactory().ensureGeneration(
            ctx.sprite_manager->getGeneration());
      }
      const PropertyHeaderContext hdr_ctx{
          .client_data = ctx.client_data,
          .sprite_manager = ctx.sprite_manager,
          .technical_items = nullptr,
          .app_settings = ctx.app_settings,
      };
      const SlotChromeColors slot_colors = resolveSlotChromeColors();
      const CreatureRowRenderContext row_ctx{
          .panel = &ctx,
          .header = &hdr_ctx,
          .slot_colors = &slot_colors,
          .commit_mode = commit_mode,
          .min_spawn_time = min_spawn_time,
          .live_mode = live_mode,
          .spacing = ImGui::GetStyle().ItemSpacing.x,
          .frame_h = ImGui::GetFrameHeight(),
          .suffix_w = ImGui::CalcTextSize("s").x + 4.0f,
      };
      for (size_t i = 0; i < edit.creature_edits.size(); ++i) {
        renderCreatureRow(i, edit.creature_edits[i], row_ctx, res);
      }
    }
  }
  ImGui::EndChild();

  ImGui::PopID();
  return res;
}

} // namespace MapEditor::UI::Properties
