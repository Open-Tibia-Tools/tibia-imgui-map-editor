#include "UI/Widgets/Properties/CreatureSpawnSections.h"

#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/Properties/PropertyFormWidgets.h"
#include "UI/Widgets/Properties/PropertyHeaderWidget.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <format>
#include <imgui.h>
#include <string>

namespace MapEditor::UI::Properties {

namespace {

constexpr std::array<const char *, 4> kDirectionLabels = {"North", "East",
                                                          "South", "West"};
constexpr std::array<const char *, 4> kDirectionArrows = {
    ICON_FA_ARROW_UP, ICON_FA_ARROW_RIGHT, ICON_FA_ARROW_DOWN,
    ICON_FA_ARROW_LEFT};

template <std::invocable ControlFn>
void renderLabeledRow(const char *label, float label_w, ControlFn &&draw_fn) {
  const float start_x = ImGui::GetCursorPosX();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(label);
  ImGui::SameLine();
  ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), start_x + label_w));
  draw_fn();
}

void renderSpawnHeader(const Domain::Spawn &spawn) {
  constexpr float kBoxSz = 36.0f;
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const ImVec2 box_max(box_min.x + kBoxSz, box_min.y + kBoxSz);
  ImGui::Dummy(ImVec2(kBoxSz, kBoxSz));

  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(box_min, box_max, ImGui::GetColorU32(ImGuiCol_FrameBg),
                    3.0f);
  dl->AddRect(box_min, box_max, ImGui::GetColorU32(ImGuiCol_Border), 3.0f);

  const char *glyph = ICON_FA_LOCATION_CROSSHAIRS;
  const ImVec2 g_sz = ImGui::CalcTextSize(glyph);
  dl->AddText(
      ImVec2(std::floor(box_min.x + (kBoxSz - g_sz.x) * 0.5f),
             std::floor(box_min.y + (kBoxSz - g_sz.y) * 0.5f)),
      ImGui::ColorConvertFloat4ToU32(SemanticColors::InfoText()), glyph);

  ImGui::SameLine();
  ImGui::BeginGroup();
  {
    Typography::ScopedFont title_font(Typography::Role::Body,
                                      Typography::Weight::Bold);
    ImGui::TextColored(SemanticColors::HeaderText(), "Spawn Point");
  }
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const std::string pos_txt =
        std::format("Center: {}, {}, {}", spawn.position.x, spawn.position.y,
                    spawn.position.z);
    ImGui::TextColored(SemanticColors::MutedText(), "%s", pos_txt.c_str());
  }
  ImGui::EndGroup();
}

[[nodiscard]] bool renderCreatureDirectionTiles(
    const Domain::Creature &creature, int32_t &direction,
    const PropertyHeaderContext &hdr_ctx, bool compact) {
  bool changed = false;
  direction = std::clamp<int32_t>(direction, 0, 3);

  constexpr float kGap = 6.0f;
  const float avail_w = std::max(140.0f, ImGui::GetContentRegionAvail().x);
  const bool two_by_two = compact && (avail_w < 210.0f);
  const int cols = two_by_two ? 2 : 4;
  const float tile_w = std::clamp(
      std::floor((avail_w - kGap * static_cast<float>(cols - 1)) /
                 static_cast<float>(cols)),
      48.0f, compact ? 64.0f : 78.0f);
  const float sprite_h = compact ? 32.0f : 38.0f;
  constexpr float kPad = 4.0f;

  float label_h = 0.0f;
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    label_h = ImGui::GetTextLineHeight();
  }
  const float tile_h = kPad + sprite_h + 3.0f + label_h + kPad;
  ImDrawList *dl = ImGui::GetWindowDrawList();

  ImGui::PushID("CreatureDirTiles");
  for (int d = 0; d < 4; ++d) {
    ImGui::PushID(d);
    if (two_by_two ? ((d % 2) != 0) : (d > 0)) {
      ImGui::SameLine(0.0f, kGap);
    }

    const bool selected = (direction == d);
    const ImVec2 t_min = ImGui::GetCursorScreenPos();
    const ImVec2 t_max(t_min.x + tile_w, t_min.y + tile_h);
    if (ImGui::InvisibleButton("##DirTile", ImVec2(tile_w, tile_h))) {
      if (direction != d) {
        direction = d;
        changed = true;
      }
    }
    const bool hovered =
        ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);

    const ImU32 bg_col = selected
        ? ImGui::ColorConvertFloat4ToU32(
              SemanticColors::FieldTint(SemanticColors::INFO, 0.24f))
        : ImGui::GetColorU32(hovered ? ImGuiCol_FrameBgHovered
                                     : ImGuiCol_FrameBg);
    const ImU32 border_col = selected
        ? ImGui::ColorConvertFloat4ToU32(SemanticColors::INFO)
        : ImGui::GetColorU32(hovered ? ImGuiCol_TextDisabled : ImGuiCol_Border);
    dl->AddRectFilled(t_min, t_max, bg_col, 4.0f);
    dl->AddRect(t_min, t_max, border_col, 4.0f, 0, selected ? 2.0f : 1.0f);

    const ImVec2 spr_min(t_min.x + kPad, t_min.y + kPad);
    const ImVec2 spr_max(t_max.x - kPad, t_min.y + kPad + sprite_h);
    if (const auto *tex = resolveCreatureDirectionTexture(creature, hdr_ctx, d);
        tex && tex->isValid()) {
      const Utils::FittedRect fit = Utils::FitSpriteInSlot(
          spr_min, spr_max,
          static_cast<float>(std::max<uint32_t>(1u, tex->getWidth())),
          static_cast<float>(std::max<uint32_t>(1u, tex->getHeight())));
      dl->AddImage(
          static_cast<ImTextureID>(static_cast<uintptr_t>(tex->id())),
          ImVec2(fit.min_x, fit.min_y), ImVec2(fit.max_x, fit.max_y),
          ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE);
    } else {
      const char *arrow = kDirectionArrows[static_cast<size_t>(d)];
      const ImVec2 asz = ImGui::CalcTextSize(arrow);
      dl->AddText(
          ImVec2(std::floor(spr_min.x + (spr_max.x - spr_min.x - asz.x) * 0.5f),
                 std::floor(spr_min.y + (spr_max.y - spr_min.y - asz.y) * 0.5f)),
          ImGui::ColorConvertFloat4ToU32(selected ? SemanticColors::InfoText()
                                                  : SemanticColors::MutedText()),
          arrow);
    }

    {
      Typography::ScopedFont lbl_font(Typography::Role::Small,
                                      selected ? Typography::Weight::Bold
                                               : Typography::Weight::Regular);
      const char *lbl = kDirectionLabels[static_cast<size_t>(d)];
      const ImVec2 lsz = ImGui::CalcTextSize(lbl);
      const ImU32 lbl_col = selected
          ? ImGui::ColorConvertFloat4ToU32(SemanticColors::HeaderText())
          : ImGui::ColorConvertFloat4ToU32(SemanticColors::MutedText());
      dl->AddText(ImVec2(std::floor(t_min.x + (tile_w - lsz.x) * 0.5f),
                         std::floor(spr_max.y + 3.0f)),
                  lbl_col, lbl);
    }

    const std::string tip =
        std::format("Face {}", kDirectionLabels[static_cast<size_t>(d)]);
    setPropertyTooltipOnHover(tip);
    ImGui::PopID();
  }
  ImGui::PopID();
  return changed;
}

} // namespace

EntitySectionResult renderCreaturePropertySection(
    const Domain::Creature &creature,
    Services::Properties::CreaturePropertyEdit &edit,
    PropertyCommitMode commit_mode, const CreatureSectionContext &ctx) {
  Typography::ScopedFont body_font(Typography::Role::Body);
  EntitySectionResult res{};
  ImGui::PushID(ctx.id_scope ? ctx.id_scope : "CreaturePropertySection");

  const PropertyHeaderContext hdr_ctx{
      .client_data = ctx.client_data,
      .sprite_manager = ctx.sprite_manager,
      .technical_items = nullptr,
      .app_settings = ctx.app_settings,
  };

  if (ctx.show_header) {
    const std::string subtitle =
        ctx.tile_pos.has_value()
            ? std::format("Pos: {}, {}, {}", ctx.tile_pos->x, ctx.tile_pos->y,
                          ctx.tile_pos->z)
            : std::string{};
    renderCreaturePropertyHeader(creature, hdr_ctx, subtitle, edit.direction);
    ImGui::Separator();
  }

  if (ctx.validation && !ctx.validation->issues.empty()) {
    renderValidationBanner(*ctx.validation);
    ImGui::Spacing();
  }

  const float label_w = ctx.compact_layout ? 104.0f : 118.0f;
  const std::string time_tip = std::format("Respawn time in seconds ({}-{})",
                                           Config::Spawn::MIN_SPAWN_TIME,
                                           Config::Spawn::MAX_SPAWN_TIME);
  renderLabeledRow("Spawn Time (s)", label_w, [&]() {
    const auto field = inputIntRange(
        "##SpawnTime", edit.spawn_time, Config::Spawn::MIN_SPAWN_TIME,
        Config::Spawn::MAX_SPAWN_TIME, commit_mode,
        {.step = 5,
         .step_fast = 60,
         .tooltip = time_tip.c_str(),
         .request_focus = ctx.focus_spawn_time});
    res.changed |= field.changed;
    res.committed |= field.committed;
  });

  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const int32_t safe_time = std::max<int32_t>(0, edit.spawn_time);
    const std::string breakdown =
        std::format("({} min {} sec)", safe_time / 60, safe_time % 60);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + label_w);
    ImGui::TextColored(SemanticColors::MutedText(), "%s", breakdown.c_str());
  }

  ImGui::Spacing();
  ImGui::TextColored(SemanticColors::HeaderText(), "Direction");
  if (renderCreatureDirectionTiles(creature, edit.direction, hdr_ctx,
                                   ctx.compact_layout)) {
    res.changed = true;
    res.committed = true;
  }

  ImGui::PopID();
  return res;
}

EntitySectionResult renderSpawnPropertySection(
    const Domain::Spawn &spawn, Services::Properties::SpawnPropertyEdit &edit,
    PropertyCommitMode commit_mode, const SpawnSectionContext &ctx) {
  Typography::ScopedFont body_font(Typography::Role::Body);
  EntitySectionResult res{};
  ImGui::PushID(ctx.id_scope ? ctx.id_scope : "SpawnPropertySection");

  if (ctx.show_header) {
    renderSpawnHeader(spawn);
    ImGui::Separator();
  }

  if (ctx.validation && !ctx.validation->issues.empty()) {
    renderValidationBanner(*ctx.validation);
    ImGui::Spacing();
  }

  const int32_t effective_max =
      std::max<int32_t>(Config::Spawn::MIN_RADIUS, ctx.max_radius);
  const float label_w = ctx.compact_layout ? 98.0f : 112.0f;

  const std::string rad_tip = std::format("Spawn radius ({}-{} tiles)",
                                          Config::Spawn::MIN_RADIUS,
                                          effective_max);
  renderLabeledRow("Spawn Radius", label_w, [&]() {
    const auto field = inputIntRange(
        "##SpawnRadius", edit.radius, Config::Spawn::MIN_RADIUS, effective_max,
        commit_mode,
        {.step = 1,
         .step_fast = 5,
         .tooltip = rad_tip.c_str(),
         .request_focus = ctx.focus_radius});
    res.changed |= field.changed;
    res.committed |= field.committed;
  });

  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const int32_t clamped_r =
        std::clamp(edit.radius, Config::Spawn::MIN_RADIUS, effective_max);
    const int32_t area = clamped_r * 2 + 1;
    const std::string area_txt = std::format("Area: {}x{} tiles", area, area);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + label_w);
    ImGui::TextColored(SemanticColors::MutedText(), "%s", area_txt.c_str());
  }

  const bool split_spawns = ctx.show_npc_radius_override.value_or(
      ctx.map != nullptr && ctx.map->getFormatProfile().usesSplitSpawns());
  if (split_spawns) {
    ImGui::Spacing();
    int32_t npc_rad = edit.npc_radius.value_or(0);
    const std::string npc_tip = std::format(
        "Split-spawn NPC radius (0 = inherit Spawn Radius, {}-{} tiles)",
        Config::Spawn::MIN_RADIUS, effective_max);
    renderLabeledRow("NPC Radius", label_w, [&]() {
      const auto field = inputIntRange(
          "##NpcRadius", npc_rad, 0, effective_max, commit_mode,
          {.step = 1, .step_fast = 5, .tooltip = npc_tip.c_str()});
      if (field.changed || field.committed) {
        edit.npc_radius = npc_rad;
        res.changed |= field.changed;
        res.committed |= field.committed;
      }
    });

    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + label_w);
      if (npc_rad > 0) {
        const int32_t clamped_n = std::clamp(npc_rad, 1, effective_max);
        const int32_t npc_area = clamped_n * 2 + 1;
        const std::string txt =
            std::format("NPC Area: {}x{} tiles", npc_area, npc_area);
        ImGui::TextColored(SemanticColors::MutedText(), "%s", txt.c_str());
      } else {
        ImGui::TextColored(SemanticColors::MutedText(),
                           "NPC Area: Inherits Spawn Radius");
      }
    }
  }

  ImGui::Spacing();
  renderLabeledRow("Contains", label_w, [&]() {
    ImGui::AlignTextToFramePadding();
    if (spawn.hasMonsters() && spawn.hasNpcs()) {
      ImGui::TextColored(SemanticColors::DangerText(),
                         ICON_FA_DRAGON " Monsters");
      ImGui::SameLine(0.0f, 0.0f);
      ImGui::TextColored(SemanticColors::MutedText(), ", ");
      ImGui::SameLine(0.0f, 0.0f);
      ImGui::TextColored(SemanticColors::InfoText(), ICON_FA_USER " NPCs");
    } else if (spawn.hasMonsters()) {
      ImGui::TextColored(SemanticColors::DangerText(),
                         ICON_FA_DRAGON " Monsters");
    } else if (spawn.hasNpcs()) {
      ImGui::TextColored(SemanticColors::InfoText(), ICON_FA_USER " NPCs");
    } else {
      ImGui::TextColored(SemanticColors::MutedText(), "None");
    }
  });

  ImGui::PopID();
  return res;
}

SpawnCreaturesPanelResult renderSpawnCreaturesPanel(
    Services::Properties::SpawnPropertyEdit &edit, int32_t &batch_spawn_time,
    PropertyCommitMode commit_mode, const SpawnCreaturesPanelContext &ctx) {
  namespace SC = SemanticColors;
  Typography::ScopedFont body_font(Typography::Role::Body);
  SpawnCreaturesPanelResult res{};
  ImGui::PushID(ctx.id_scope ? ctx.id_scope : "SpawnCreaturesPanel");

  {
    Typography::ScopedFont title_font(Typography::Role::Body,
                                      Typography::Weight::Bold);
    const std::string header =
        std::format("Creatures in Spawn ({})", edit.creature_edits.size());
    ImGui::TextColored(SC::HeaderText(), "%s", header.c_str());
  }
  ImGui::Separator();

  // Compact batch control bar: numeric Spawn Time + [Change all spawn time]
  const bool has_creatures = !edit.creature_edits.empty();
  const float sp = ImGui::GetStyle().ItemSpacing.x;
  constexpr float kBatchInputW = 104.0f;
  (void)inputIntRange(
      "##BatchSpawnTime", batch_spawn_time, Config::Spawn::MIN_SPAWN_TIME,
      Config::Spawn::MAX_SPAWN_TIME, PropertyCommitMode::Buffered,
      {.step = 5,
       .step_fast = 60,
       .width = kBatchInputW,
       .tooltip = "Batch respawn time in seconds (1-86400)"});

  ImGui::SameLine(0.0f, sp);
  if (!has_creatures) {
    ImGui::BeginDisabled(true);
  }
  if (ImGui::Button("Change all spawn time", ImVec2(-FLT_MIN, 0.0f))) {
    const int32_t clamped = std::clamp<int32_t>(
        batch_spawn_time, Config::Spawn::MIN_SPAWN_TIME,
        Config::Spawn::MAX_SPAWN_TIME);
    batch_spawn_time = clamped;
    for (auto &entry : edit.creature_edits) {
      if (entry.spawn_time != clamped) {
        entry.spawn_time = clamped;
        res.changed = true;
      }
    }
  }
  if (!has_creatures) {
    ImGui::EndDisabled();
  }
  setPropertyTooltipOnHover(
      has_creatures
          ? "Set this spawn time on all creatures listed in this spawn"
          : "No creatures inside this spawn radius",
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::Separator();

  if (ImGui::BeginChild("##SpawnCreaturesScroll", ImVec2(0.0f, 0.0f),
                        ImGuiChildFlags_None)) {
    if (!has_creatures) {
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
      constexpr float kRowH = 34.0f;
      constexpr float kIconSz = 24.0f;
      constexpr float kEntryTimeW = 104.0f;
      const float frame_h = ImGui::GetFrameHeight();
      const float suffix_w = ImGui::CalcTextSize("s").x + 4.0f;
      const float input_col_w = kEntryTimeW + suffix_w;

      for (size_t i = 0; i < edit.creature_edits.size(); ++i) {
        auto &entry = edit.creature_edits[i];
        ImGui::PushID(static_cast<int>(i));

        const float avail_w = ImGui::GetContentRegionAvail().x;
        const float click_w = std::max(100.0f, avail_w - input_col_w - sp);
        const ImVec2 row_min = ImGui::GetCursorScreenPos();
        const ImVec2 row_max(row_min.x + click_w, row_min.y + kRowH);

        if (ImGui::Selectable("##CreatureJumpRow", false,
                              ImGuiSelectableFlags_None,
                              ImVec2(click_w, kRowH))) {
          res.jump_to_pos = entry.pos;
        }
        const std::string jump_tip = std::format(
            "Click to center map on ({}, {}, {})", entry.pos.x, entry.pos.y,
            entry.pos.z);
        setPropertyTooltipOnHover(jump_tip);

        ImDrawList *dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(row_min, row_max, true);

        if (entry.spawn_time != entry.original_spawn_time) {
          dl->AddRectFilled(
              ImVec2(row_min.x, row_min.y + 3.0f),
              ImVec2(row_min.x + 2.5f, row_max.y - 3.0f),
              ImGui::ColorConvertFloat4ToU32(SC::INFO), 1.0f);
        }

        const float icon_y = std::floor(row_min.y + (kRowH - kIconSz) * 0.5f);
        const ImVec2 icon_min(row_min.x + 5.0f, icon_y);
        const ImVec2 icon_max(icon_min.x + kIconSz, icon_min.y + kIconSz);
        dl->AddRectFilled(icon_min, icon_max,
                          ImGui::GetColorU32(ImGuiCol_FrameBg), 2.0f);
        dl->AddRect(icon_min, icon_max, ImGui::GetColorU32(ImGuiCol_Border),
                    2.0f);

        bool drew_sprite = false;
        if (ctx.client_data && ctx.sprite_manager) {
          const Rendering::Texture *tex = nullptr;
          if (ctx.map) {
            if (const Domain::Tile *tile = ctx.map->getTile(entry.pos);
                tile && tile->getCreature()) {
              tex = resolveCreatureDirectionTexture(
                  *tile->getCreature(), hdr_ctx, tile->getCreature()->direction);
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
            dl->AddImage(
                static_cast<ImTextureID>(static_cast<uintptr_t>(tex->id())),
                ImVec2(fit.min_x, fit.min_y), ImVec2(fit.max_x, fit.max_y),
                ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE);
            drew_sprite = true;
          }
        }
        if (!drew_sprite) {
          const char *glyph = entry.is_npc ? ICON_FA_USER : ICON_FA_DRAGON;
          const ImVec2 gsz = ImGui::CalcTextSize(glyph);
          dl->AddText(
              ImVec2(std::floor(icon_min.x + (kIconSz - gsz.x) * 0.5f),
                     std::floor(icon_min.y + (kIconSz - gsz.y) * 0.5f)),
              ImGui::ColorConvertFloat4ToU32(entry.is_npc ? SC::InfoText()
                                                          : SC::DangerText()),
              glyph);
        }

        const float text_x = icon_max.x + 7.0f;
        const char *display_name =
            entry.name.empty() ? "Unnamed Creature" : entry.name.c_str();
        {
          Typography::ScopedFont bold_f(Typography::Role::Body,
                                        Typography::Weight::Bold);
          dl->AddText(ImVec2(text_x, std::floor(row_min.y + 2.0f)),
                      ImGui::ColorConvertFloat4ToU32(SC::HeaderText()),
                      display_name);
        }
        {
          Typography::ScopedFont small_f(Typography::Role::Small);
          const std::string meta =
              entry.is_npc
                  ? std::format("({}, {}) - NPC", entry.pos.x, entry.pos.y)
                  : std::format("({}, {})", entry.pos.x, entry.pos.y);
          const float meta_y =
              std::floor(row_max.y - ImGui::GetTextLineHeight() - 2.0f);
          dl->AddText(ImVec2(text_x, meta_y),
                      ImGui::ColorConvertFloat4ToU32(SC::MutedText()),
                      meta.c_str());
        }
        dl->PopClipRect();

        ImGui::SameLine(0.0f, sp);
        const float y_off = std::max(0.0f, std::floor((kRowH - frame_h) * 0.5f));
        ImGui::BeginGroup();
        if (y_off > 0.0f) {
          ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(sp, 0.0f));
          ImGui::Dummy(ImVec2(0.0f, y_off));
          ImGui::PopStyleVar(1);
        }
        const auto field = inputIntRange(
            "##EntrySpawnTime", entry.spawn_time, Config::Spawn::MIN_SPAWN_TIME,
            Config::Spawn::MAX_SPAWN_TIME, commit_mode,
            {.step = 5,
             .step_fast = 60,
             .width = kEntryTimeW,
             .tooltip = "Spawn time in seconds (1-86400)"});
        res.changed |= field.changed;
        res.committed |= field.committed;

        ImGui::SameLine(0.0f, 3.0f);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(SC::MutedText(), "s");
        ImGui::EndGroup();
        ImGui::PopID();
      }
    }
  }
  ImGui::EndChild();

  ImGui::PopID();
  return res;
}

} // namespace MapEditor::UI::Properties
