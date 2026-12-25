#include "SpawnCreatureRenderer.h"

#include "Domain/Creature.h"
#include "Domain/Spawn.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "UI/Utils/PreviewUtils.h"
#include <cstdint>
#include <imgui.h>
#include <string>

namespace MapEditor::UI::BrowseTile {

namespace {

constexpr float kPreviewSize = 64.0f;

void renderPlaceholderBox(ImVec2 box_min, ImVec2 box_max, const char *glyph,
                          ImU32 fill_color, ImU32 text_color) {
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(box_min, box_max, fill_color);
  dl->AddRect(box_min, box_max, IM_COL32(80, 80, 80, 255));
  const ImVec2 glyph_size = ImGui::CalcTextSize(glyph);
  const ImVec2 glyph_pos(box_min.x + (kPreviewSize - glyph_size.x) * 0.5f,
                         box_min.y + (kPreviewSize - glyph_size.y) * 0.5f);
  dl->AddText(glyph_pos, text_color, glyph);
}

void renderSpawnCell(const Domain::Spawn *spawn, bool &spawn_selected,
                     bool &creature_selected, int &selected_index) {
  const float cell_width = ImGui::GetContentRegionAvail().x;
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                       (cell_width - kPreviewSize) * 0.5f);
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const ImVec2 box_max(box_min.x + kPreviewSize, box_min.y + kPreviewSize);

  if (spawn) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImU32 fill_color = spawn_selected ? IM_COL32(255, 220, 80, 255)
                                            : IM_COL32(200, 180, 50, 255);
    dl->AddRectFilled(box_min, box_max, fill_color);
    dl->AddRect(box_min, box_max, IM_COL32(255, 220, 80, 255));
    const ImVec2 s_size = ImGui::CalcTextSize("S");
    const ImVec2 s_pos(box_min.x + (kPreviewSize - s_size.x) * 0.5f,
                       box_min.y + (kPreviewSize - s_size.y) * 0.5f);
    dl->AddText(s_pos, IM_COL32(0, 0, 0, 255), "S");
  } else {
    renderPlaceholderBox(box_min, box_max, "-", IM_COL32(50, 50, 50, 255),
                         IM_COL32(100, 100, 100, 255));
  }

  ImGui::PushID("spawn_select");
  if (ImGui::InvisibleButton("spawn_btn", ImVec2(kPreviewSize, kPreviewSize)) &&
      spawn) {
    spawn_selected = true;
    creature_selected = false;
    selected_index = -1;
  }
  ImGui::PopID();

  const std::string spawn_text =
      spawn ? ("r=" + std::to_string(spawn->radius)) : "-";
  const float text_width = ImGui::CalcTextSize(spawn_text.c_str()).x;
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                       (cell_width - text_width) * 0.5f);
  if (spawn) {
    ImGui::TextUnformatted(spawn_text.c_str());
  } else {
    ImGui::TextDisabled("%s", spawn_text.c_str());
  }
}

void renderCreatureCell(const Domain::Creature *creature,
                        Services::ClientDataService *client_data,
                        Services::SpriteManager *sprite_manager,
                        bool &spawn_selected, bool &creature_selected,
                        int &selected_index) {
  const float cell_width = ImGui::GetContentRegionAvail().x;
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                       (cell_width - kPreviewSize) * 0.5f);
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const ImVec2 box_max(box_min.x + kPreviewSize, box_min.y + kPreviewSize);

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
    if (preview.texture) {
      ImGui::Dummy(ImVec2(kPreviewSize, kPreviewSize));
      const auto fit = Utils::FitSpriteInSlot(box_min, box_max, preview.width,
                                              preview.height);
      ImDrawList *dl = ImGui::GetWindowDrawList();
      dl->AddImage(
          reinterpret_cast<void *>(static_cast<intptr_t>(preview.texture->id())),
          ImVec2(fit.min_x, fit.min_y), ImVec2(fit.max_x, fit.max_y));
      if (creature_selected) {
        dl->AddRect(box_min, box_max, IM_COL32(255, 255, 0, 255), 0.0f, 0,
                    2.0f);
      }
      rendered_sprite = true;
    }
  }

  if (!rendered_sprite) {
    if (creature) {
      renderPlaceholderBox(box_min, box_max, "C", IM_COL32(80, 80, 80, 255),
                           IM_COL32(200, 200, 200, 255));
    } else {
      renderPlaceholderBox(box_min, box_max, "-", IM_COL32(50, 50, 50, 255),
                           IM_COL32(100, 100, 100, 255));
    }
    ImGui::Dummy(ImVec2(kPreviewSize, kPreviewSize));
  }

  ImGui::SetCursorScreenPos(box_min);
  ImGui::PushID("creature_select");
  if (ImGui::InvisibleButton("creature_btn",
                             ImVec2(kPreviewSize, kPreviewSize)) &&
      creature) {
    creature_selected = true;
    spawn_selected = false;
    selected_index = -1;
  }
  ImGui::PopID();

  const std::string creature_text = creature ? creature->name : "-";
  const float text_width = ImGui::CalcTextSize(creature_text.c_str()).x;
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                       (cell_width - text_width) * 0.5f);
  if (creature) {
    ImGui::TextUnformatted(creature_text.c_str());
  } else {
    ImGui::TextDisabled("%s", creature_text.c_str());
  }
}

} // namespace

SpawnCreatureRenderer::SpawnCreatureRenderer(
    Services::SpriteManager *spriteManager,
    Services::ClientDataService *clientData)
    : sprite_manager_(spriteManager), client_data_(clientData) {}

void SpawnCreatureRenderer::setContext(Services::SpriteManager *spriteManager,
                                       Services::ClientDataService *clientData) {
  sprite_manager_ = spriteManager;
  client_data_ = clientData;
}

void SpawnCreatureRenderer::render(const Domain::Tile *current_tile,
                                   bool &spawn_selected,
                                   bool &creature_selected,
                                   int &selected_index) {
  if (!current_tile) {
    return;
  }

  ImGui::TextUnformatted("Spawn/Creature");

  constexpr float kSpawnBoxHeight = 105.0f;
  ImGui::BeginChild("SpawnCreatureList", ImVec2(0, kSpawnBoxHeight), true);

  const Domain::Spawn *spawn =
      current_tile->hasSpawn() ? current_tile->getSpawn() : nullptr;
  const Domain::Creature *creature =
      current_tile->hasCreature() ? current_tile->getCreature() : nullptr;

  if (ImGui::BeginTable("SpawnCreatureTable", 2,
                        ImGuiTableFlags_BordersInnerV |
                            ImGuiTableFlags_SizingStretchSame)) {
    ImGui::TableNextRow();

    ImGui::TableNextColumn();
    renderSpawnCell(spawn, spawn_selected, creature_selected, selected_index);

    ImGui::TableNextColumn();
    renderCreatureCell(creature, client_data_, sprite_manager_, spawn_selected,
                       creature_selected, selected_index);

    ImGui::EndTable();
  }
  ImGui::EndChild();
}

} // namespace MapEditor::UI::BrowseTile
