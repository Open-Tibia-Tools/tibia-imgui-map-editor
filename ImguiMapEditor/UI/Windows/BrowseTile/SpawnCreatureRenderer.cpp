#include "UI/Windows/BrowseTile/SpawnCreatureRenderer.h"

#include "Domain/Creature.h"
#include "Domain/Spawn.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/PreviewUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <cmath>
#include <cstdint>
#include <format>
#include <imgui.h>
#include <string>

namespace MapEditor::UI::BrowseTile {

namespace {

namespace SC = SemanticColors;
constexpr float kPreviewSize = 64.0f;

void renderThemedBox(ImDrawList *dl, ImVec2 box_min, ImVec2 box_max,
                     const char *glyph, ImU32 fill_color, ImU32 border_color,
                     ImU32 text_color, float border_thickness = 1.0f) {
  dl->AddRectFilled(box_min, box_max, fill_color, 3.0f);
  dl->AddRect(box_min, box_max, border_color, 3.0f, 0, border_thickness);
  const ImVec2 glyph_size = ImGui::CalcTextSize(glyph);
  const ImVec2 glyph_pos(
      std::floor(box_min.x + (kPreviewSize - glyph_size.x) * 0.5f),
      std::floor(box_min.y + (kPreviewSize - glyph_size.y) * 0.5f));
  dl->AddText(glyph_pos, text_color, glyph);
}

void renderSpawnCell(const Domain::Spawn *spawn, bool is_selected,
                     bool can_edit_properties, bool can_delete,
                     SpawnCreatureActionKind &out_action) {
  const float cell_width = ImGui::GetContentRegionAvail().x;
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                       std::max(0.0f, (cell_width - kPreviewSize) * 0.5f));
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const ImVec2 box_max(box_min.x + kPreviewSize, box_min.y + kPreviewSize);

  ImDrawList *dl = ImGui::GetWindowDrawList();
  if (spawn) {
    const ImU32 fill_col = ImGui::ColorConvertFloat4ToU32(
        is_selected ? SC::FieldTint(SC::WARNING, 0.36f)
                    : SC::BadgeBg(SC::WARNING));
    const ImU32 border_col = ImGui::ColorConvertFloat4ToU32(
        is_selected ? SC::WARNING : SC::WarningText());
    const ImU32 glyph_col = ImGui::ColorConvertFloat4ToU32(SC::WarningText());
    renderThemedBox(dl, box_min, box_max, ICON_FA_FIRE, fill_col, border_col,
                    glyph_col, is_selected ? 2.0f : 1.0f);
  } else {
    renderThemedBox(dl, box_min, box_max, "-",
                    ImGui::GetColorU32(ImGuiCol_FrameBg),
                    ImGui::GetColorU32(ImGuiCol_Border),
                    ImGui::ColorConvertFloat4ToU32(SC::MutedText()));
  }

  ImGui::PushID("spawn_select");
  if (ImGui::InvisibleButton("spawn_btn", ImVec2(kPreviewSize, kPreviewSize)) &&
      spawn) {
    out_action = SpawnCreatureActionKind::SelectSpawn;
  }
  if (spawn && ImGui::IsItemHovered() &&
      ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
    out_action = SpawnCreatureActionKind::OpenSpawnProperties;
  }
  if (spawn && ImGui::IsItemHovered() &&
      ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    out_action = SpawnCreatureActionKind::SelectSpawn;
  }
  if (spawn && ImGui::BeginPopupContextItem("##SpawnCellCtx")) {
    if (ImGui::MenuItem(ICON_FA_SLIDERS " Properties...", nullptr, false,
                        can_edit_properties)) {
      out_action = SpawnCreatureActionKind::OpenSpawnProperties;
    }
    if (ImGui::MenuItem(ICON_FA_TRASH " Delete Spawn", nullptr, false,
                        can_delete)) {
      out_action = SpawnCreatureActionKind::DeleteSpawn;
    }
    ImGui::EndPopup();
  }
  ImGui::PopID();

  const std::string spawn_text =
      spawn ? std::format("r={}", spawn->radius) : std::string("-");
  Typography::ScopedFont small_f(Typography::Role::Small);
  const float text_width = ImGui::CalcTextSize(spawn_text.c_str()).x;
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                       std::max(0.0f, (cell_width - text_width) * 0.5f));
  if (spawn) {
    ImGui::TextColored(SC::HeaderText(), "%s", spawn_text.c_str());
  } else {
    ImGui::TextColored(SC::MutedText(), "%s", spawn_text.c_str());
  }
}

void renderCreatureCell(const Domain::Creature *creature,
                        Services::ClientDataService *client_data,
                        Services::SpriteManager *sprite_manager,
                        bool is_selected, bool can_edit_properties,
                        bool can_delete, SpawnCreatureActionKind &out_action) {
  const float cell_width = ImGui::GetContentRegionAvail().x;
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                       std::max(0.0f, (cell_width - kPreviewSize) * 0.5f));
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const ImVec2 box_max(box_min.x + kPreviewSize, box_min.y + kPreviewSize);

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImU32 frame_fill = ImGui::GetColorU32(ImGuiCol_FrameBg);
  const ImU32 border_col = is_selected
                               ? ImGui::ColorConvertFloat4ToU32(SC::INFO)
                               : ImGui::GetColorU32(ImGuiCol_Border);
  bool rendered_sprite = false;

  if (creature && client_data && sprite_manager) {
    const auto preview =
        (creature->outfit.lookType > 0 || creature->outfit.lookItem > 0)
            ? Utils::GetCreaturePreview(*client_data, *sprite_manager,
                                        creature->outfit)
            : Utils::GetCreaturePreview(
                  *client_data, *sprite_manager, creature->name,
                  {.kind = creature->is_npc
                               ? Utils::CreaturePreviewKind::Npc
                               : Utils::CreaturePreviewKind::Monster});
    if (preview.texture && preview.texture->isValid()) {
      dl->AddRectFilled(box_min, box_max, frame_fill, 3.0f);
      const ImVec2 inner_min(box_min.x + 2.0f, box_min.y + 2.0f);
      const ImVec2 inner_max(box_max.x - 2.0f, box_max.y - 2.0f);
      const auto fit = Utils::FitSpriteInSlot(inner_min, inner_max,
                                              preview.width, preview.height);
      dl->AddImage(
          static_cast<ImTextureID>(
              static_cast<uintptr_t>(preview.texture->id())),
          ImVec2(fit.min_x, fit.min_y), ImVec2(fit.max_x, fit.max_y),
          ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE);
      dl->AddRect(box_min, box_max, border_col, 3.0f, 0,
                  is_selected ? 2.0f : 1.0f);
      rendered_sprite = true;
    }
  }

  if (!rendered_sprite) {
    if (creature) {
      renderThemedBox(dl, box_min, box_max, ICON_FA_DRAGON, frame_fill,
                      border_col,
                      ImGui::ColorConvertFloat4ToU32(SC::HeaderText()),
                      is_selected ? 2.0f : 1.0f);
    } else {
      renderThemedBox(dl, box_min, box_max, "-", frame_fill,
                      ImGui::GetColorU32(ImGuiCol_Border),
                      ImGui::ColorConvertFloat4ToU32(SC::MutedText()));
    }
  }

  ImGui::PushID("creature_select");
  if (ImGui::InvisibleButton("creature_btn",
                             ImVec2(kPreviewSize, kPreviewSize)) &&
      creature) {
    out_action = SpawnCreatureActionKind::SelectCreature;
  }
  if (creature && ImGui::IsItemHovered() &&
      ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
    out_action = SpawnCreatureActionKind::OpenCreatureProperties;
  }
  if (creature && ImGui::IsItemHovered() &&
      ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    out_action = SpawnCreatureActionKind::SelectCreature;
  }
  if (creature && ImGui::BeginPopupContextItem("##CreatureCellCtx")) {
    if (ImGui::MenuItem(ICON_FA_SLIDERS " Properties...", nullptr, false,
                        can_edit_properties)) {
      out_action = SpawnCreatureActionKind::OpenCreatureProperties;
    }
    if (ImGui::MenuItem(ICON_FA_TRASH " Delete Creature", nullptr, false,
                        can_delete)) {
      out_action = SpawnCreatureActionKind::DeleteCreature;
    }
    ImGui::EndPopup();
  }
  ImGui::PopID();

  const std::string creature_text = creature ? creature->name : std::string("-");
  Typography::ScopedFont small_f(Typography::Role::Small);
  const float text_width = ImGui::CalcTextSize(creature_text.c_str()).x;
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                       std::max(0.0f, (cell_width - text_width) * 0.5f));
  if (creature) {
    ImGui::TextColored(SC::HeaderText(), "%s", creature_text.c_str());
  } else {
    ImGui::TextColored(SC::MutedText(), "%s", creature_text.c_str());
  }
}

} // namespace

SpawnCreatureRenderer::SpawnCreatureRenderer(
    Services::SpriteManager *sprite_manager,
    Services::ClientDataService *client_data)
    : sprite_manager_(sprite_manager), client_data_(client_data) {}

void SpawnCreatureRenderer::setContext(
    Services::SpriteManager *sprite_manager,
    Services::ClientDataService *client_data) {
  sprite_manager_ = sprite_manager;
  client_data_ = client_data;
}

SpawnCreatureActionKind SpawnCreatureRenderer::render(
    const Domain::Tile *current_tile,
    Services::Properties::PropertyTargetKind selected_kind,
    bool can_edit_properties, bool can_delete) {
  SpawnCreatureActionKind action = SpawnCreatureActionKind::None;
  if (!current_tile) {
    return action;
  }

  Typography::ScopedFont body_f(Typography::Role::Body);
  ImGui::TextColored(SC::HeaderText(), "Spawn / Creature");

  constexpr float kSpawnBoxHeight = 104.0f;
  if (ImGui::BeginChild("SpawnCreatureList", ImVec2(0.0f, kSpawnBoxHeight),
                        ImGuiChildFlags_Borders)) {
    const Domain::Spawn *spawn =
        current_tile->hasSpawn() ? current_tile->getSpawn() : nullptr;
    const Domain::Creature *creature =
        current_tile->hasCreature() ? current_tile->getCreature() : nullptr;

    if (ImGui::BeginTable("SpawnCreatureTable", 2,
                          ImGuiTableFlags_BordersInnerV |
                              ImGuiTableFlags_SizingStretchSame)) {
      ImGui::TableNextRow();

      ImGui::TableNextColumn();
      renderSpawnCell(spawn,
                      selected_kind ==
                          Services::Properties::PropertyTargetKind::Spawn,
                      can_edit_properties, can_delete, action);

      ImGui::TableNextColumn();
      renderCreatureCell(creature, client_data_, sprite_manager_,
                         selected_kind ==
                             Services::Properties::PropertyTargetKind::Creature,
                         can_edit_properties, can_delete, action);

      ImGui::EndTable();
    }
  }
  ImGui::EndChild();
  return action;
}

} // namespace MapEditor::UI::BrowseTile
