#pragma once

#include "Application/MapTabManager.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Core/TileIndicatorTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/ItemType.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/TechnicalItemRegistry.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Map/MapContextMenu.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace ContextMenuVisualIconTests {

inline void requireIcon(bool condition, const std::string &msg) {
  if (!condition) {
    throw std::runtime_error(msg);
  }
}

inline void verifySpawnHeadlessRender(
    MapEditor::AppLogic::EditorSession *session,
    const MapEditor::Domain::Position &spawnPos,
    const MapEditor::UI::MapContextMenu::BrushCandidate &spawnCand,
    const MapEditor::Services::TechnicalItemRegistry &techItems,
    const MapEditor::Brushes::BrushRegistry &registry) {
  using MapEditor::Brushes::BrushPickMode;
  using MapEditor::Brushes::ResolvedBrushSelection;
  using MapEditor::Domain::Item;
  using MapEditor::Domain::Position;
  using MapEditor::UI::MapContextMenu;

  TestHarness::ScopedHeadlessImGui headlessImGui;
  MapContextMenu ctxMenu;
  ctxMenu.setTechnicalItemRegistry(&techItems);
  ctxMenu.setBrushRegistry(&registry);
  ctxMenu.setSelectBrushCandidateCallback(
      [](const ResolvedBrushSelection &) { return std::string("Spawn"); });
  ctxMenu.setGetBrushCandidatesCallback(
      [&](const Position &, const Item *, BrushPickMode mode) {
        MapContextMenu::BrushCandidateGroup grp;
        if (mode == BrushPickMode::Spawn) {
          grp.candidates.push_back(spawnCand);
        }
        return grp;
      });

  auto renderFrame = [&](bool openPopup) {
    TestHarness::runImGuiFrame([&] {
      if (ImGui::Begin("SpawnContextMenuTestCanvas")) {
        if (openPopup) {
          ctxMenu.show(spawnPos);
        }
        ctxMenu.render(MapContextMenu::SessionContext{
                           .document = session, .history = session},
                       nullptr);
      }
      ImGui::End();
    });
  };
  renderFrame(true);
  renderFrame(false);
  requireIcon(ctxMenu.isOpen(),
              "MapContextMenu must stay open when rendering Select Spawn");

  const ImDrawData *drawData = ImGui::GetDrawData();
  const ImTextureID fontTexId = ImGui::GetIO().Fonts->TexRef.GetTexID();
  bool sawSpawnWash = false;
  bool sawDarkBorder = false;
  bool sawExternalTexture = false;
  for (const ImDrawList *dl : drawData->CmdLists) {
    for (const ImDrawVert &v : dl->VtxBuffer) {
      if (v.col == IM_COL32(255, 0, 255, 128)) {
        sawSpawnWash = true;
      } else if (v.col == IM_COL32(13, 13, 18, 255)) {
        sawDarkBorder = true;
      }
    }
    for (const ImDrawCmd &cmd : dl->CmdBuffer) {
      if (cmd.ElemCount > 0 && cmd.GetTexID() != fontTexId) {
        sawExternalTexture = true;
      }
    }
  }
  requireIcon(sawSpawnWash && sawDarkBorder,
              "MapContextMenu Select Spawn must render purple TileIndicatorType::Spawn badge");
  requireIcon(!sawExternalTexture,
              "MapContextMenu Select Spawn must not bind an external PNG toolbar button texture");
}

inline void runAll() {
  using MapEditor::Brushes::BrushController;
  using MapEditor::Brushes::BrushPickMode;
  using MapEditor::Brushes::BrushRegistry;
  using MapEditor::Core::TileIndicatorType;
  using MapEditor::Domain::House;
  using MapEditor::Domain::ItemGroup;
  using MapEditor::Domain::ItemType;
  using MapEditor::Domain::Position;
  using MapEditor::Domain::Spawn;
  using MapEditor::Domain::Tile;
  using MapEditor::UI::MapContextMenu;

  MapEditor::Services::ClientDataService clientData;
  ItemType techStair;
  techStair.server_id = 459;
  techStair.client_id = 469;
  techStair.group = ItemGroup::Ground;
  clientData.getItemTypes().push_back(techStair);
  clientData.rebuildItemIndexes();

  MapEditor::Services::TechnicalItemRegistry techItems;
  MapEditor::AppLogic::MapTabManager tabs;
  tabs.setClientData(&clientData);
  tabs.createNewMap(32, 32, 1098);
  auto *session = tabs.getActiveSession();
  auto *sessionMap = session->getMap();

  auto normalHouse = std::make_unique<House>(10);
  normalHouse->name = "Oak Villa";
  sessionMap->addHouse(std::move(normalHouse));

  auto guildHall = std::make_unique<House>(40);
  guildHall->name = "Knight Hall";
  guildHall->is_guildhall = true;
  sessionMap->addHouse(std::move(guildHall));

  const Position spawnPos{10, 5, 7};
  Tile *spawnTile = sessionMap->getOrCreateTile(spawnPos);
  spawnTile->setSpawn(std::make_unique<Spawn>(spawnPos, 3));

  BrushRegistry registry;
  BrushController controller;
  controller.initialize(sessionMap, &session->getHistoryManager(), &clientData);
  controller.setBrushRegistry(&registry);

  const MapContextMenu::BrushVisualIconContext iconCtx{
      .document = session,
      .sprite_manager = nullptr,
      .technical_items = &techItems};

  // Select Spawn -> purple TileIndicatorType::Spawn map-tile badge (never PNG button).
  const auto spawnList =
      controller.resolveBrushesFromTile(*spawnTile, BrushPickMode::Spawn);
  requireIcon(spawnList.size() == 1, "Precondition: Spawn candidate resolved");
  const MapContextMenu::BrushCandidate spawnCand{
      .selection = spawnList.candidates.front(), .name = "Spawn"};
  const auto spawnIcon = MapContextMenu::resolveBrushCandidateIcon(
      spawnCand, BrushPickMode::Spawn, ICON_FA_FIRE, iconCtx);
  const auto spawnVis =
      MapEditor::Core::getTileIndicatorVisual(spawnIcon.indicator);
  requireIcon(spawnIcon.indicator == TileIndicatorType::Spawn &&
                  spawnIcon.textureId == ImTextureID{} &&
                  spawnIcon.hasCustomVisual() && spawnVis.r == 255 &&
                  spawnVis.g == 0 && spawnVis.b == 255 &&
                  std::string_view(spawnVis.fullLabel) == "spawn",
              "Select Spawn must resolve to purple TileIndicatorType::Spawn badge without PNG texture");

  const MapContextMenu::BrushCandidate nullBrushSpawnCand{
      .selection = {.brush = nullptr, .mode = BrushPickMode::Spawn},
      .name = "Spawn"};
  const auto nullBrushSpawnIcon = MapContextMenu::resolveBrushCandidateIcon(
      nullBrushSpawnCand, BrushPickMode::Spawn, ICON_FA_FIRE, iconCtx);
  requireIcon(nullBrushSpawnIcon.indicator == TileIndicatorType::Spawn &&
                  nullBrushSpawnIcon.textureId == ImTextureID{},
              "Select Spawn must resolve to TileIndicatorType::Spawn even when brush is null");

  const auto smartSpawnIcon = MapContextMenu::resolveBrushCandidateIcon(
      spawnCand, BrushPickMode::Smart, ICON_FA_FIRE, iconCtx);
  requireIcon(smartSpawnIcon.indicator == TileIndicatorType::Spawn &&
                  smartSpawnIcon.textureId == ImTextureID{},
              "SpawnBrush under Smart mode must also resolve to TileIndicatorType::Spawn");

  // House / GuildHall / HouseExit / Technical RAW / Door without sprites.
  const MapContextMenu::BrushCandidate houseCand{
      .selection = {.brush = controller.getHouseBrush(),
                    .mode = BrushPickMode::House,
                    .houseId = 10u},
      .name = "Oak Villa (#10)"};
  const auto houseIcon = MapContextMenu::resolveBrushCandidateIcon(
      houseCand, BrushPickMode::House, ICON_FA_HOUSE, iconCtx);
  requireIcon(houseIcon.indicator == TileIndicatorType::House &&
                  houseIcon.textureId == ImTextureID{},
              "Select House must resolve to TileIndicatorType::House");

  const MapContextMenu::BrushCandidate guildCand{
      .selection = {.brush = controller.getHouseBrush(),
                    .mode = BrushPickMode::House,
                    .houseId = 40u},
      .name = "Knight Hall (#40)"};
  const auto guildIcon = MapContextMenu::resolveBrushCandidateIcon(
      guildCand, BrushPickMode::House, ICON_FA_HOUSE, iconCtx);
  requireIcon(guildIcon.indicator == TileIndicatorType::GuildHall &&
                  guildIcon.textureId == ImTextureID{},
              "Select House on guildhall must resolve to TileIndicatorType::GuildHall");

  const MapContextMenu::BrushCandidate exitCand{
      .selection = {.brush = controller.getHouseExitBrush(),
                    .mode = BrushPickMode::HouseExit,
                    .houseExitHouseId = 10u},
      .name = "Oak Villa (#10)"};
  const auto exitIcon = MapContextMenu::resolveBrushCandidateIcon(
      exitCand, BrushPickMode::HouseExit, ICON_FA_RIGHT_FROM_BRACKET, iconCtx);
  requireIcon(exitIcon.indicator == TileIndicatorType::HouseEntry &&
                  exitIcon.textureId == ImTextureID{},
              "Select House Exit must resolve to TileIndicatorType::HouseEntry");

  const MapContextMenu::BrushCandidate techRawCand{
      .selection = {.mode = BrushPickMode::Raw, .rawItemId = 459u},
      .name = "RAW #459"};
  const auto techRawIcon = MapContextMenu::resolveBrushCandidateIcon(
      techRawCand, BrushPickMode::Raw, ICON_FA_CUBE, iconCtx);
  requireIcon(techRawIcon.indicator == TileIndicatorType::TechInvisibleStair &&
                  techRawIcon.textureId == ImTextureID{},
              "Select RAW on technical item 459 must resolve to TechInvisibleStair badge");

  const MapContextMenu::BrushCandidate doorCand{
      .selection = {.brush = controller.getNormalDoorBrush(),
                    .mode = BrushPickMode::Door},
      .name = "Normal Door"};
  const auto doorIcon = MapContextMenu::resolveBrushCandidateIcon(
      doorCand, BrushPickMode::Door, ICON_FA_DOOR_CLOSED, iconCtx);
  requireIcon(doorIcon.indicator == TileIndicatorType::None &&
                  doorIcon.textureId == ImTextureID{} &&
                  !doorIcon.hasCustomVisual() && doorIcon.faGlyph != nullptr,
              "Select Doorbrush without loaded sprites must fall back to glyph, never a toolbar PNG");

  verifySpawnHeadlessRender(session, spawnPos, spawnCand, techItems, registry);
  std::cout << "[PASS] ContextMenuVisualIconTests\n";
}

} // namespace ContextMenuVisualIconTests
