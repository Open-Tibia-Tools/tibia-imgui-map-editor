#include "UI/Widgets/Properties/CreatureSpawnSections.h"

#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Spawn.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Widgets/Properties/PropertyHeaderWidget.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cmath>
#include <concepts>
#include <format>
#include <imgui.h>
#include <string>

namespace MapEditor::UI::Properties {

namespace {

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

} // namespace

EntitySectionResult renderCreaturePropertySection(
    const Domain::Creature &creature,
    Services::Properties::CreaturePropertyEdit &edit,
    PropertyCommitMode commit_mode, const CreatureSectionContext &ctx) {
  Typography::ScopedFont body_font(Typography::Role::Body);
  EntitySectionResult res{};
  ImGui::PushID(ctx.id_scope ? ctx.id_scope : "CreaturePropertySection");

  if (ctx.show_header) {
    const std::string subtitle =
        ctx.tile_pos.has_value()
            ? std::format("Pos: {}, {}, {}", ctx.tile_pos->x, ctx.tile_pos->y,
                          ctx.tile_pos->z)
            : std::string{};
    renderCreaturePropertyHeader(creature,
                                 {.client_data = ctx.client_data,
                                  .sprite_manager = ctx.sprite_manager,
                                  .technical_items = nullptr,
                                  .app_settings = ctx.app_settings},
                                 subtitle, edit.direction);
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
  renderLabeledRow("Direction", label_w, [&]() {
    if (inputDirectionCombo("##CreatureDir", edit.direction)) {
      res.changed = true;
      res.committed = true;
    }
  });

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

    ImGui::Spacing();
    renderLabeledRow("Kinds", label_w, [&]() {
      if (spawn.hasMonsters() && spawn.hasNpcs()) {
        renderStatusPill("Monster", SemanticColors::DANGER,
                         SemanticColors::DangerText(), ICON_FA_DRAGON);
        ImGui::SameLine();
        renderStatusPill("NPC", SemanticColors::INFO,
                         SemanticColors::InfoText(), ICON_FA_USER);
      } else if (spawn.hasMonsters()) {
        renderStatusPill("Monster", SemanticColors::DANGER,
                         SemanticColors::DangerText(), ICON_FA_DRAGON);
      } else if (spawn.hasNpcs()) {
        renderStatusPill("NPC", SemanticColors::INFO,
                         SemanticColors::InfoText(), ICON_FA_USER);
      } else {
        renderStatusPill("None", SemanticColors::MUTED,
                         SemanticColors::MutedText());
      }
    });
  }

  ImGui::PopID();
  return res;
}

} // namespace MapEditor::UI::Properties
