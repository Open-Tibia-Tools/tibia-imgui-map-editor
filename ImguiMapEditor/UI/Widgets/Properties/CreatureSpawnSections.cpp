#include "UI/Widgets/Properties/CreatureSpawnSections.h"

#include "Core/TileIndicatorTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Spawn.h"
#include "Rendering/Core/Texture.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/Properties/PropertyFormWidgets.h"
#include "UI/Widgets/Properties/PropertyHeaderWidget.h"
#include "UI/Widgets/TileIndicatorPainter.h"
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
constexpr std::array<const char *, 4> kShortDirectionLabels = {"N", "E", "S",
                                                               "W"};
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
  constexpr float kInset = 2.0f;
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const ImVec2 box_max(box_min.x + kBoxSz, box_min.y + kBoxSz);
  ImGui::Dummy(ImVec2(kBoxSz, kBoxSz));

  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(box_min, box_max, ImGui::GetColorU32(ImGuiCol_FrameBg),
                    3.0f);
  dl->AddRect(box_min, box_max, ImGui::GetColorU32(ImGuiCol_Border), 3.0f);
  drawTileIndicator(dl, Core::TileIndicatorType::Spawn,
                    ImVec2(box_min.x + kInset, box_min.y + kInset),
                    ImVec2(box_max.x - kInset, box_max.y - kInset));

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

  constexpr float kGap = 4.0f;
  const float avail_w = std::max(140.0f, ImGui::GetContentRegionAvail().x);
  const bool two_by_two = compact && (avail_w < 170.0f);
  const int cols = two_by_two ? 2 : 4;
  const float tile_w = std::clamp(
      std::floor((avail_w - kGap * static_cast<float>(cols - 1)) /
                 static_cast<float>(cols)),
      38.0f, compact ? 64.0f : 78.0f);
  const float sprite_h = compact ? 28.0f : 38.0f;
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
      const char *lbl = (compact && tile_w < 56.0f)
                            ? kShortDirectionLabels[static_cast<size_t>(d)]
                            : kDirectionLabels[static_cast<size_t>(d)];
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

void renderAreaCaption(float label_w, const char *prefix, int32_t radius,
                       int32_t effective_max) {
  Typography::ScopedFont small_font(Typography::Role::Small);
  const int32_t clamped_r =
      std::clamp(radius, Config::Spawn::MIN_RADIUS, effective_max);
  const int32_t area = clamped_r * 2 + 1;
  const std::string area_txt = std::format("{}: {}x{} tiles", prefix, area, area);
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + label_w);
  ImGui::TextColored(SemanticColors::MutedText(), "%s", area_txt.c_str());
}

void renderLiveContainsRow(const Services::Properties::SpawnPropertyEdit &edit,
                           float label_w) {
  size_t monster_count = 0u;
  size_t npc_count = 0u;
  for (const auto &entry : edit.creature_edits) {
    if (entry.marked_for_delete) {
      continue;
    }
    if (entry.is_npc) {
      ++npc_count;
    } else {
      ++monster_count;
    }
  }

  renderLabeledRow("Contains", label_w, [&]() {
    ImGui::AlignTextToFramePadding();
    if (monster_count == 0u && npc_count == 0u) {
      ImGui::TextColored(SemanticColors::MutedText(), "Empty");
      return;
    }
    if (monster_count > 0u) {
      const std::string m_txt = std::format(
          "{} {} {}", ICON_FA_DRAGON, monster_count,
          monster_count == 1u ? "Monster" : "Monsters");
      ImGui::TextColored(SemanticColors::DangerText(), "%s", m_txt.c_str());
    }
    if (monster_count > 0u && npc_count > 0u) {
      ImGui::SameLine(0.0f, 0.0f);
      ImGui::TextColored(SemanticColors::MutedText(), ", ");
      ImGui::SameLine(0.0f, 0.0f);
    }
    if (npc_count > 0u) {
      const std::string n_txt =
          std::format("{} {} {}", ICON_FA_USER, npc_count,
                      npc_count == 1u ? "NPC" : "NPCs");
      ImGui::TextColored(SemanticColors::InfoText(), "%s", n_txt.c_str());
    }
  });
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

  const float label_w = ctx.compact_layout ? 86.0f : 118.0f;
  const std::string time_tip = std::format("Respawn time in seconds ({}-{})",
                                           Config::Spawn::MIN_SPAWN_TIME,
                                           Config::Spawn::MAX_SPAWN_TIME);
  renderLabeledRow(ctx.compact_layout ? "Respawn (s)" : "Spawn Time (s)",
                   label_w, [&]() {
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
  const bool split_spawns = ctx.show_npc_radius_override.value_or(
      ctx.map != nullptr && ctx.map->getFormatProfile().usesSplitSpawns());
  const bool npc_only = split_spawns && spawn.hasNpcs() && !spawn.hasMonsters();
  const bool separate_mode = split_spawns && edit.separate_npc_radius;
  const float label_w =
      ctx.compact_layout ? (npc_only ? 108.0f : (separate_mode ? 98.0f : 82.0f))
                         : (npc_only ? 132.0f : 118.0f);

  const char *primary_label =
      separate_mode
          ? "Monster Radius"
          : (npc_only ? "NPC Spawn Radius"
                      : (ctx.compact_layout ? "Radius" : "Spawn Radius"));
  const std::string primary_tip =
      separate_mode
          ? std::format("Canary *-monster.xml spawn radius ({}-{} tiles)",
                        Config::Spawn::MIN_RADIUS, effective_max)
          : (npc_only
                 ? std::format("Canary *-npc.xml spawn radius ({}-{} tiles)",
                               Config::Spawn::MIN_RADIUS, effective_max)
                 : std::format("Spawn radius ({}-{} tiles)",
                               Config::Spawn::MIN_RADIUS, effective_max));

  renderLabeledRow(primary_label, label_w, [&]() {
    const auto field = inputIntRange(
        "##SpawnRadius", edit.radius, Config::Spawn::MIN_RADIUS, effective_max,
        commit_mode,
        {.step = 1,
         .step_fast = 5,
         .tooltip = primary_tip.c_str(),
         .request_focus = ctx.focus_radius});
    if (field.changed || field.committed) {
      if (split_spawns && !edit.separate_npc_radius) {
        edit.npc_radius = npc_only ? edit.radius : 0;
      }
      res.changed |= field.changed;
      res.committed |= field.committed;
    }
  });
  renderAreaCaption(label_w, separate_mode ? "Monster Area" : "Area",
                    edit.radius, effective_max);

  if (split_spawns) {
    ImGui::Spacing();
    if (ImGui::Checkbox("Separate NPC radius", &edit.separate_npc_radius)) {
      if (edit.separate_npc_radius) {
        if (edit.npc_radius.value_or(0) <= 0) {
          edit.npc_radius = std::clamp(edit.radius, Config::Spawn::MIN_RADIUS,
                                       effective_max);
        }
        res.changed = true;
      } else {
        edit.npc_radius = npc_only ? edit.radius : 0;
        res.changed = true;
        res.committed = true;
      }
    }
    setPropertyTooltipOnHover(
        "Canary split spawns (*-monster.xml and *-npc.xml) allow distinct "
        "Monster and NPC radii sharing the same spawn center tile");

    if (edit.separate_npc_radius) {
      ImGui::Spacing();
      int32_t npc_rad = edit.npc_radius.value_or(0);
      const std::string npc_tip = std::format(
          "Canary *-npc.xml spawn radius for this shared center "
          "(0 = inherit Monster Radius, {}-{} tiles)",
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

      if (npc_rad > 0) {
        renderAreaCaption(label_w, "NPC Area", npc_rad, effective_max);
      } else {
        Typography::ScopedFont small_font(Typography::Role::Small);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + label_w);
        ImGui::TextColored(SemanticColors::MutedText(),
                           "NPC Area: Inherits Monster Radius");
      }
    }
  }

  ImGui::Spacing();
  renderLiveContainsRow(edit, label_w);

  ImGui::PopID();
  return res;
}

} // namespace MapEditor::UI::Properties
