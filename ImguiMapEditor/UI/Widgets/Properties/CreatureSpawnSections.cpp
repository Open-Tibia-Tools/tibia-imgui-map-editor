#include "UI/Widgets/Properties/CreatureSpawnSections.h"

#include "Core/TileIndicatorTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/Spawn.h"
#include "Rendering/Core/Texture.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ImGuiTexture.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/Properties/PropertyFormWidgets.h"
#include "UI/Widgets/Properties/PropertyHeaderWidget.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "Utils/StackFormat.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <imgui.h>
#include <string_view>

namespace MapEditor::UI::Properties {

namespace {

constexpr std::array<const char *, 4> kDirectionArrows = {
    ICON_FA_ARROW_UP, ICON_FA_ARROW_RIGHT, ICON_FA_ARROW_DOWN,
    ICON_FA_ARROW_LEFT};

template <std::invocable ControlFn>
void renderCreatureLabeledRow(const char *label, float label_w, ControlFn &&draw_fn) {
  const float start_x = ImGui::GetCursorPosX();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(label);
  ImGui::SameLine();
  ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), start_x + label_w));
  draw_fn();
}

void renderSpawnHeader(const Domain::Spawn &spawn, bool split_spawns) {
  constexpr float kBoxSz = 36.0f;
  constexpr float kInset = 2.0f;
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const ImVec2 box_max(box_min.x + kBoxSz, box_min.y + kBoxSz);
  ImGui::Dummy(ImVec2(kBoxSz, kBoxSz));

  const bool npc_only = split_spawns && spawn.isNpcOnly();
  const bool monster_only = split_spawns && spawn.isMonsterOnly();
  const Core::TileIndicatorType indicator =
      npc_only ? Core::TileIndicatorType::NpcSpawn
               : Core::TileIndicatorType::Spawn;
  const char *title = npc_only       ? "NPC Spawn Point"
                      : monster_only ? "Monster Spawn Point"
                                     : "Spawn Point";

  ImDrawList *dl = ImGui::GetWindowDrawList();
  drawSpriteSlotChrome(dl, box_min, box_max);
  drawTileIndicator(dl, indicator,
                    ImVec2(box_min.x + kInset, box_min.y + kInset),
                    ImVec2(box_max.x - kInset, box_max.y - kInset));

  ImGui::SameLine();
  ImGui::BeginGroup();
  {
    Typography::ScopedFont title_font(Typography::Role::Body,
                                      Typography::Weight::Bold);
    ImGui::TextColored(SemanticColors::HeaderText(), "%s", title);
  }
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    std::array<char, 64> pos_buf{};
    const std::string_view pos_txt = MapEditor::Utils::formatToStack(
        pos_buf, "Center: {}, {}, {}", spawn.position.x, spawn.position.y,
        spawn.position.z);
    ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::MutedText());
    ImGui::TextUnformatted(pos_txt.data(), pos_txt.data() + pos_txt.size());
    ImGui::PopStyleColor();
  }
  ImGui::EndGroup();
}

[[nodiscard]] bool renderCreatureDirectionTiles(
    const Domain::Creature &creature, int32_t &direction,
    const PropertyHeaderContext &hdr_ctx, bool compact) {
  bool changed = false;
  direction = std::clamp<int32_t>(direction, 0, 3);

  constexpr float kGap = 4.0f;
  const float tile_sz = compact ? 32.0f : 40.0f;
  const SlotChromeColors slot_colors = resolveSlotChromeColors();
  const float inset = (slot_colors.style == Core::SlotStyle::Sunken)
                          ? 2.0f
                          : (tile_sz >= 36.0f ? 4.0f : 3.0f);
  const float start_x = ImGui::GetCursorPosX();
  const float avail_w = std::max(tile_sz, ImGui::GetContentRegionAvail().x);
  const int max_per_row = std::max(
      1, static_cast<int>(std::floor((avail_w + kGap) / (tile_sz + kGap))));
  const int per_row = (max_per_row < 4 && max_per_row >= 2)
                          ? 2
                          : std::min(4, max_per_row);
  ImDrawList *dl = ImGui::GetWindowDrawList();

  ImGui::PushID("CreatureDirTiles");
  int col = 0;
  for (int d = 0; d < 4; ++d) {
    if (col > 0) {
      ImGui::SameLine(0.0f, kGap);
    } else if (d > 0) {
      ImGui::SetCursorPosX(start_x);
    }

    ImGui::PushID(d);
    const bool selected = (direction == d);
    const ImVec2 t_min = ImGui::GetCursorScreenPos();
    const ImVec2 t_max(t_min.x + tile_sz, t_min.y + tile_sz);
    if (ImGui::InvisibleButton("##DirTile", ImVec2(tile_sz, tile_sz))) {
      if (direction != d) {
        direction = d;
        changed = true;
      }
    }
    const bool hovered =
        ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);

    drawSpriteSlotChrome(dl, t_min, t_max,
                         {.selected = selected, .hovered = hovered},
                         &slot_colors);

    const ImVec2 spr_min(std::floor(t_min.x + inset),
                         std::floor(t_min.y + inset));
    const ImVec2 spr_max(std::floor(t_max.x - inset),
                         std::floor(t_max.y - inset));
    if (const auto *tex = resolveCreatureDirectionTexture(creature, hdr_ctx, d);
        tex && tex->isValid()) {
      const Utils::FittedRect fit = Utils::FitSpriteInSlot(
          spr_min, spr_max,
          static_cast<float>(std::max<uint32_t>(1u, tex->getWidth())),
          static_cast<float>(std::max<uint32_t>(1u, tex->getHeight())));
      UI::addImageNearest(
          dl, Core::TextureHandle::fromUint(tex->id()),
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

    setPropertyTooltipOnHover(kDirectionLabels[static_cast<size_t>(d)]);
    ImGui::PopID();

    if (++col >= per_row) {
      col = 0;
    }
  }
  ImGui::PopID();
  return changed;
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

  renderCreatureLabeledRow("Contains", label_w, [&]() {
    ImGui::AlignTextToFramePadding();
    if (monster_count == 0u && npc_count == 0u) {
      ImGui::TextColored(SemanticColors::MutedText(), "Empty");
      return;
    }
    if (monster_count > 0u) {
      std::array<char, 64> m_buf{};
      const std::string_view m_txt = MapEditor::Utils::formatToStack(
          m_buf, "{} {} {}", ICON_FA_DRAGON, monster_count,
          monster_count == 1u ? "Monster" : "Monsters");
      ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::DangerText());
      ImGui::TextUnformatted(m_txt.data(), m_txt.data() + m_txt.size());
      ImGui::PopStyleColor();
    }
    if (monster_count > 0u && npc_count > 0u) {
      ImGui::SameLine(0.0f, 0.0f);
      ImGui::TextColored(SemanticColors::MutedText(), ", ");
      ImGui::SameLine(0.0f, 0.0f);
    }
    if (npc_count > 0u) {
      std::array<char, 64> n_buf{};
      const std::string_view n_txt = MapEditor::Utils::formatToStack(
          n_buf, "{} {} {}", ICON_FA_USER, npc_count,
          npc_count == 1u ? "NPC" : "NPCs");
      ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::InfoText());
      ImGui::TextUnformatted(n_txt.data(), n_txt.data() + n_txt.size());
      ImGui::PopStyleColor();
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
    std::array<char, 64> sub_buf{};
    const std::string_view subtitle =
        ctx.tile_pos.has_value()
            ? MapEditor::Utils::formatToStack(sub_buf, "Pos: {}, {}, {}",
                                              ctx.tile_pos->x, ctx.tile_pos->y,
                                              ctx.tile_pos->z)
            : std::string_view{};
    renderCreaturePropertyHeader(creature, hdr_ctx, subtitle, edit.direction);
    ImGui::Separator();
  }

  if (ctx.validation && !ctx.validation->issues.empty()) {
    renderValidationBanner(*ctx.validation);
    ImGui::Spacing();
  }

  const char *time_label =
      ctx.compact_layout ? "Respawn (s)" : "Spawn Time (s)";
  const float base_label_w = ctx.compact_layout ? 82.0f : 98.0f;
  const float max_label_w =
      std::max(ImGui::CalcTextSize(time_label).x,
               ImGui::CalcTextSize("Direction").x);
  const float label_w =
      std::max(base_label_w,
               std::ceil(max_label_w + ImGui::GetStyle().ItemSpacing.x));
  const int32_t min_spawn_time =
      ctx.map
          ? std::max<int32_t>(
                Config::Spawn::MIN_SPAWN_TIME,
                Domain::resolveFormatRules(ctx.map->getFormatProfile())
                    .min_spawn_time_sec)
          : Config::Spawn::MIN_SPAWN_TIME;
  std::array<char, 64> time_tip_buf{};
  const std::string_view time_tip = MapEditor::Utils::formatToStack(
      time_tip_buf, "Respawn time in seconds ({}-{})", min_spawn_time,
      Config::Spawn::MAX_SPAWN_TIME);
  renderCreatureLabeledRow(time_label, label_w, [&]() {
    const auto field = inputIntRange(
        "##SpawnTime", edit.spawn_time, min_spawn_time,
        Config::Spawn::MAX_SPAWN_TIME, commit_mode,
        {.step = 5,
         .step_fast = 60,
         .tooltip = time_tip.data(),
         .request_focus = ctx.focus_spawn_time});
    res.changed |= field.changed;
    res.committed |= field.committed;
  });

  if (!creature.is_npc && ctx.map &&
      ctx.map->getFormatProfile().usesSplitSpawns()) {
    ImGui::Spacing();
    bool has_custom_weight = edit.weight.has_value();
    renderCreatureLabeledRow("Weight", label_w, [&]() {
      if (ImGui::Checkbox("##CustomWeight", &has_custom_weight)) {
        if (has_custom_weight) {
          edit.weight = 1u;
        } else {
          edit.weight.reset();
        }
        res.changed = true;
        res.committed = true;
      }
      setPropertyTooltipOnHover(
          "Enable explicit Canary/Crystal monster spawn weight "
          "(unchecked = omit attribute, server default 1)");
      ImGui::SameLine();
      if (edit.weight.has_value()) {
        int32_t w_val = static_cast<int32_t>(std::min<uint32_t>(
            *edit.weight,
            static_cast<uint32_t>(Config::Spawn::MAX_CREATURE_WEIGHT)));
        const auto field = inputIntRange(
            "##MonsterWeight", w_val, Config::Spawn::MIN_CREATURE_WEIGHT,
            Config::Spawn::MAX_CREATURE_WEIGHT, commit_mode,
            {.step = 10,
             .step_fast = 50,
             .tooltip = "Weighted spawn selection chance (1-100000; 0 is "
                        "clamped to 1 if total tile weight is 0)"});
        if (field.changed || field.committed) {
          edit.weight = static_cast<uint32_t>(std::max<int32_t>(0, w_val));
          res.changed |= field.changed;
          res.committed |= field.committed;
        }
      } else {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(SemanticColors::MutedText(), "Default (1)");
      }
    });
    if (edit.weight.has_value() && *edit.weight == 0u) {
      Typography::ScopedFont small_f(Typography::Role::Small);
      ImGui::TextColored(
          SemanticColors::WarningText(),
          "Weight 0 causes CrystalServer underflow if total tile weight is 0 "
          "(clamped to 1 on save).");
    }
  }

  ImGui::Separator();
  renderCreatureLabeledRow("Direction", label_w, [&]() {
    if (renderCreatureDirectionTiles(creature, edit.direction, hdr_ctx,
                                     ctx.compact_layout)) {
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

  const int32_t effective_max =
      std::max<int32_t>(Config::Spawn::MIN_RADIUS, ctx.max_radius);
  const bool split_spawns = ctx.show_npc_radius_override.value_or(
      ctx.map != nullptr && ctx.map->getFormatProfile().usesSplitSpawns());

  if (ctx.show_header) {
    renderSpawnHeader(spawn, split_spawns);
    ImGui::Separator();
  }

  if (ctx.validation && !ctx.validation->issues.empty()) {
    renderValidationBanner(*ctx.validation);
    ImGui::Spacing();
  }

  const bool npc_only = split_spawns && spawn.hasNpcs() && !spawn.hasMonsters();
  const bool separate_mode = split_spawns && !npc_only && edit.separate_npc_radius;
  const char *primary_label =
      separate_mode
          ? (ctx.compact_layout ? "Monster" : "Monster Radius")
          : (npc_only ? "NPC Radius"
                      : (ctx.compact_layout ? "Radius" : "Spawn Radius"));
  const float base_label_w = ctx.compact_layout ? 82.0f : 118.0f;
  float max_label_w = ImGui::CalcTextSize(primary_label).x;
  if (separate_mode) {
    max_label_w = std::max(max_label_w, ImGui::CalcTextSize("NPC Radius").x);
  }
  if (!ctx.compact_layout) {
    max_label_w = std::max(max_label_w, ImGui::CalcTextSize("Contains").x);
  }
  const float label_w =
      std::max(base_label_w,
               std::ceil(max_label_w + ImGui::GetStyle().ItemSpacing.x));
  std::array<char, 96> primary_tip_buf{};
  const std::string_view primary_tip =
      separate_mode
          ? MapEditor::Utils::formatToStack(
                primary_tip_buf,
                "Canary *-monster.xml spawn radius ({}-{} tiles)",
                Config::Spawn::MIN_RADIUS, effective_max)
          : (npc_only
                 ? MapEditor::Utils::formatToStack(
                       primary_tip_buf,
                       "Canary *-npc.xml spawn radius ({}-{} tiles)",
                       Config::Spawn::MIN_RADIUS, effective_max)
                 : MapEditor::Utils::formatToStack(
                       primary_tip_buf, "Spawn radius ({}-{} tiles)",
                       Config::Spawn::MIN_RADIUS, effective_max));

  if (edit.radius < Config::Spawn::MIN_RADIUS) {
    edit.radius = Config::Spawn::MIN_RADIUS;
  }
  renderCreatureLabeledRow(primary_label, label_w, [&]() {
    const auto field = inputIntRange(
        "##SpawnRadius", edit.radius, Config::Spawn::MIN_RADIUS,
        effective_max, commit_mode,
        {.step = 1,
         .step_fast = 5,
         .tooltip = primary_tip.data(),
         .request_focus = ctx.focus_radius});
    if (field.changed || field.committed) {
      if (split_spawns && !separate_mode) {
        edit.npc_radius = npc_only ? edit.radius : 0;
      }
      res.changed |= field.changed;
      res.committed |= field.committed;
    }
  });

  if (split_spawns && spawn.isDualKind()) {
    ImGui::Spacing();
    const int32_t resolved_npc_rad =
        (edit.npc_radius.has_value() && *edit.npc_radius > 0)
            ? *edit.npc_radius
            : edit.radius;
    int32_t npc_rad =
        std::clamp(resolved_npc_rad, Config::Spawn::MIN_RADIUS, effective_max);
    std::array<char, 160> npc_tip_buf{};
    const std::string_view npc_tip = MapEditor::Utils::formatToStack(
        npc_tip_buf,
        "Canary *-npc.xml spawn radius for this legacy shared center "
        "({}-{} tiles; use Parity Validator to split into a dedicated NPC spawn)",
        Config::Spawn::MIN_RADIUS, effective_max);
    renderCreatureLabeledRow("NPC Radius", label_w, [&]() {
      const auto field = inputIntRange(
          "##NpcRadius", npc_rad, Config::Spawn::MIN_RADIUS, effective_max,
          commit_mode,
          {.step = 1, .step_fast = 5, .tooltip = npc_tip.data()});
      if (field.changed || field.committed) {
        edit.separate_npc_radius = true;
        edit.npc_radius = npc_rad;
        res.changed |= field.changed;
        res.committed |= field.committed;
      }
    });
  }

  if (!ctx.compact_layout) {
    ImGui::Spacing();
    renderLiveContainsRow(edit, label_w);
  }

  ImGui::PopID();
  return res;
}

} // namespace MapEditor::UI::Properties
