#pragma once

#include "Application/MapTabManager.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Data/WallNode.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/WallBrush.h"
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
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/BrushPreviewResolver.h"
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
    MapEditor::Brushes::BrushController &controller,
    const MapEditor::Services::TechnicalItemRegistry &techItems,
    const MapEditor::Brushes::BrushRegistry &registry) {
  using MapEditor::UI::MapContextMenu;

  TestHarness::ScopedHeadlessImGui headlessImGui;
  MapContextMenu ctxMenu;
  ctxMenu.setTechnicalItemRegistry(&techItems);
  ctxMenu.setBrushRegistry(&registry);

  auto renderFrame = [&](bool openPopup) {
    TestHarness::runImGuiFrame([&] {
      if (ImGui::Begin("SpawnContextMenuTestCanvas")) {
        if (openPopup) {
          ctxMenu.show(spawnPos);
        }
        (void)ctxMenu.render(MapContextMenu::RenderContext{
            .document = session,
            .history = session,
            .brush_controller = &controller,
        });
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

inline void verifyDoorPreviewAndPrecedence(
    MapEditor::Brushes::BrushController &controller,
    MapEditor::Brushes::BrushRegistry &registry,
    MapEditor::Services::ClientDataService &clientData,
    const MapEditor::UI::MapContextMenu::BrushVisualIconContext &iconCtx) {
  using MapEditor::Brushes::BrushPickMode;
  using MapEditor::Brushes::BrushPreviewKind;
  using MapEditor::Brushes::DoorNode;
  using MapEditor::Brushes::DoorType;
  using MapEditor::Brushes::WallAlign;
  using MapEditor::Brushes::WallBrush;
  using MapEditor::Core::TileIndicatorType;
  using MapEditor::Domain::ItemType;
  using MapEditor::UI::MapContextMenu;
  using MapEditor::UI::Utils::ResolveBrushDisplayServerId;
  using MapEditor::UI::Utils::ResolveBrushPreview;

  auto *normalDoor = controller.getNormalDoorBrush();
  requireIcon(normalDoor != nullptr && normalDoor->getLookId() == 0,
              "Precondition: built-in Normal Door brush starts with lookId == 0");
  requireIcon(normalDoor->getFallbackItemId() == 0 &&
                  normalDoor->getPreviewDescriptor().kind ==
                      BrushPreviewKind::Symbolic &&
                  !ResolveBrushDisplayServerId(normalDoor, &clientData)
                       .has_value(),
              "Built-in DoorBrush without registered wall doors must report Symbolic");

  const MapContextMenu::BrushCandidate doorCand{
      .selection = {.brush = normalDoor, .mode = BrushPickMode::Door},
      .name = "Normal Door"};
  const auto doorIcon = MapContextMenu::resolveBrushCandidateIcon(
      doorCand, BrushPickMode::Door, ICON_FA_DOOR_CLOSED, iconCtx);
  requireIcon(doorIcon.indicator == TileIndicatorType::DoorNormal &&
                  !doorIcon.texture.isValid() &&
                  doorIcon.hasCustomVisual() && doorIcon.faGlyph != nullptr &&
                  std::string_view(doorIcon.faGlyph) == ICON_FA_DOOR_CLOSED,
              "Select Doorbrush without previewItemId must resolve TileIndicatorType::DoorNormal badge");

  // Register a wall with a Normal door item and verify built-in DoorBrush
  // (lookId == 0) never leaks an arbitrary WallBrush door item via
  // getFallbackItemId(), while explicit lookId still reports ServerItem.
  constexpr uint16_t kDoorServerId = 1210u;
  ItemType doorItem;
  doorItem.server_id = kDoorServerId;
  doorItem.client_id = 1632;
  clientData.getMutableItemDefinitionStore().upsertItem(std::move(doorItem));

  auto wallBrush =
      std::make_unique<WallBrush>("Test Door Wall", 1025, registry);
  wallBrush->addWallItem(WallAlign::Horizontal, 1025, 10);
  DoorNode normalDoorNode;
  normalDoorNode.type = DoorType::Normal;
  normalDoorNode.items.push_back(kDoorServerId);
  wallBrush->addDoorItem(WallAlign::Horizontal, normalDoorNode);
  registry.addBrush(std::move(wallBrush));

  requireIcon(normalDoor->getFallbackItemId() == 0 &&
                  normalDoor->getPreviewDescriptor().kind ==
                      BrushPreviewKind::Symbolic &&
                  !ResolveBrushDisplayServerId(normalDoor, &clientData)
                       .has_value(),
              "Built-in DoorBrush (lookId == 0) must stay Symbolic even when a WallBrush defines a matching door");
  const auto resolvedSymbolicPreview =
      ResolveBrushPreview(normalDoor, &clientData, nullptr);
  requireIcon(resolvedSymbolicPreview.fallbackLabel == normalDoor->getName(),
              "Built-in DoorBrush symbolic preview must preserve brush name label");

  MapEditor::Brushes::DoorBrush explicitDoor("Explicit Door", kDoorServerId,
                                             DoorType::Normal, registry);
  requireIcon(explicitDoor.getFallbackItemId() == kDoorServerId &&
                  explicitDoor.getPreviewDescriptor().kind ==
                      BrushPreviewKind::ServerItem &&
                  ResolveBrushDisplayServerId(&explicitDoor, &clientData)
                          .value_or(0u) == kDoorServerId,
              "DoorBrush with explicit lookId must report ServerItem matching lookId");

  auto *lockedDoor = controller.getLockedDoorBrush();
  requireIcon(lockedDoor != nullptr && lockedDoor->getFallbackItemId() == 0 &&
                  lockedDoor->getPreviewDescriptor().kind ==
                      BrushPreviewKind::Symbolic,
              "Built-in DoorBrush for an unregistered DoorType must stay Symbolic");

  // Every built-in Door brush must resolve its distinct TileIndicatorType.
  using MapEditor::UI::Utils::resolveBrushIndicator;
  requireIcon(resolveBrushIndicator(controller.getNormalDoorBrush(),
                                    &clientData, nullptr) ==
                  TileIndicatorType::DoorNormal,
              "Normal Door must resolve DoorNormal");
  requireIcon(resolveBrushIndicator(controller.getNormalAltDoorBrush(),
                                    &clientData, nullptr) ==
                  TileIndicatorType::DoorNormalAlt,
              "Normal Alt Door must resolve DoorNormalAlt");
  requireIcon(resolveBrushIndicator(controller.getLockedDoorBrush(),
                                    &clientData, nullptr) ==
                  TileIndicatorType::DoorLocked,
              "Locked Door must resolve DoorLocked");
  requireIcon(resolveBrushIndicator(controller.getQuestDoorBrush(),
                                    &clientData, nullptr) ==
                  TileIndicatorType::DoorQuest,
              "Quest Door must resolve DoorQuest");
  requireIcon(resolveBrushIndicator(controller.getMagicDoorBrush(),
                                    &clientData, nullptr) ==
                  TileIndicatorType::DoorMagic,
              "Magic Door must resolve DoorMagic");
  requireIcon(resolveBrushIndicator(controller.getArchwayBrush(),
                                    &clientData, nullptr) ==
                  TileIndicatorType::DoorArchway,
              "Archway must resolve DoorArchway");
  requireIcon(resolveBrushIndicator(controller.getWindowBrush(),
                                    &clientData, nullptr) ==
                  TileIndicatorType::DoorWindow,
              "Window must resolve DoorWindow");
  requireIcon(resolveBrushIndicator(controller.getHatchWindowBrush(),
                                    &clientData, nullptr) ==
                  TileIndicatorType::DoorHatchWindow,
              "Hatch Window must resolve DoorHatchWindow");

  const MapContextMenu::BrushCandidate doorWithUnloadedPreview{
      .selection = {.brush = normalDoor,
                    .mode = BrushPickMode::Door,
                    .previewItemId = kDoorServerId},
      .name = "Normal Door"};
  const auto unloadedDoorIcon = MapContextMenu::resolveBrushCandidateIcon(
      doorWithUnloadedPreview, BrushPickMode::Door, ICON_FA_DOOR_CLOSED,
      iconCtx);
  requireIcon(unloadedDoorIcon.indicator == TileIndicatorType::DoorNormal &&
                  !unloadedDoorIcon.texture.isValid() &&
                  unloadedDoorIcon.hasCustomVisual() &&
                  unloadedDoorIcon.faGlyph != nullptr &&
                  std::string_view(unloadedDoorIcon.faGlyph) ==
                      ICON_FA_DOOR_CLOSED,
              "Select Doorbrush with previewItemId and no sprites must fall back to DoorNormal indicator badge");

  // Door candidate with previewItemId must take precedence over brush fallback,
  // whereas non-Door modes prefer brush fallback over previewItemId.
  const MapContextMenu::BrushCandidate doorTechPreviewCand{
      .selection = {.brush = normalDoor,
                    .mode = BrushPickMode::Door,
                    .previewItemId = 459u},
      .name = "Normal Door (preview item)"};
  const auto doorTechPreviewIcon = MapContextMenu::resolveBrushCandidateIcon(
      doorTechPreviewCand, BrushPickMode::Door, ICON_FA_DOOR_CLOSED, iconCtx);
  requireIcon(doorTechPreviewIcon.indicator ==
                  TileIndicatorType::TechInvisibleStair &&
                  !doorTechPreviewIcon.texture.isValid() &&
                  doorTechPreviewIcon.faGlyph != nullptr &&
                  std::string_view(doorTechPreviewIcon.faGlyph) ==
                      ICON_FA_DOOR_CLOSED,
              "Door candidate with previewItemId must resolve previewItemId visual");

  const MapContextMenu::BrushCandidate fallbackOnlyCand{
      .selection = {.brush = controller.getOptionalBorderBrush(),
                    .mode = BrushPickMode::Door},
      .name = "Door fallback probe"};
  const auto fallbackOnlyIcon = MapContextMenu::resolveBrushCandidateIcon(
      fallbackOnlyCand, BrushPickMode::Door, ICON_FA_DOOR_CLOSED, iconCtx);
  requireIcon(fallbackOnlyIcon.indicator == TileIndicatorType::OptionalBorder,
              "Precondition: Door mode uses brush fallback when previewItemId is absent");

  const MapContextMenu::BrushCandidate precedenceProbeCand{
      .selection = {.brush = controller.getOptionalBorderBrush(),
                    .mode = BrushPickMode::Door,
                    .previewItemId = 459u},
      .name = "Door precedence probe"};
  const auto doorPrecedenceIcon = MapContextMenu::resolveBrushCandidateIcon(
      precedenceProbeCand, BrushPickMode::Door, ICON_FA_DOOR_CLOSED, iconCtx);
  requireIcon(doorPrecedenceIcon.indicator ==
                  TileIndicatorType::TechInvisibleStair,
              "Door candidate previewItemId must take precedence over brush fallback");

  const auto groundPrecedenceIcon = MapContextMenu::resolveBrushCandidateIcon(
      precedenceProbeCand, BrushPickMode::Ground, ICON_FA_LAYER_GROUP, iconCtx);
  requireIcon(groundPrecedenceIcon.indicator ==
                  TileIndicatorType::OptionalBorder,
              "Non-Door candidate must still prefer brush fallback over previewItemId");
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
  clientData.setItems({techStair});

  MapEditor::Services::TechnicalItemRegistry techItems;
  MapEditor::AppLogic::MapTabManager tabs;
  tabs.setClientData(&clientData);
  {
    auto initMap = std::make_unique<MapEditor::Domain::ChunkedMap>();
    initMap->createNew(32, 32, 1098);
    tabs.openMap(std::move(initMap));
  }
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
                  !spawnIcon.texture.isValid() &&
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
                  !nullBrushSpawnIcon.texture.isValid(),
              "Select Spawn must resolve to TileIndicatorType::Spawn even when brush is null");

  const auto smartSpawnIcon = MapContextMenu::resolveBrushCandidateIcon(
      spawnCand, BrushPickMode::Smart, ICON_FA_FIRE, iconCtx);
  requireIcon(smartSpawnIcon.indicator == TileIndicatorType::Spawn &&
                  !smartSpawnIcon.texture.isValid(),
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
                  !houseIcon.texture.isValid(),
              "Select House must resolve to TileIndicatorType::House");

  const MapContextMenu::BrushCandidate guildCand{
      .selection = {.brush = controller.getHouseBrush(),
                    .mode = BrushPickMode::House,
                    .houseId = 40u},
      .name = "Knight Hall (#40)"};
  const auto guildIcon = MapContextMenu::resolveBrushCandidateIcon(
      guildCand, BrushPickMode::House, ICON_FA_HOUSE, iconCtx);
  requireIcon(guildIcon.indicator == TileIndicatorType::GuildHall &&
                  !guildIcon.texture.isValid(),
              "Select House on guildhall must resolve to TileIndicatorType::GuildHall");

  const MapContextMenu::BrushCandidate exitCand{
      .selection = {.brush = controller.getHouseExitBrush(),
                    .mode = BrushPickMode::HouseExit,
                    .houseExitHouseId = 10u},
      .name = "Oak Villa (#10)"};
  const auto exitIcon = MapContextMenu::resolveBrushCandidateIcon(
      exitCand, BrushPickMode::HouseExit, ICON_FA_RIGHT_FROM_BRACKET, iconCtx);
  requireIcon(exitIcon.indicator == TileIndicatorType::HouseEntry &&
                  !exitIcon.texture.isValid(),
              "Select House Exit must resolve to TileIndicatorType::HouseEntry");

  const MapContextMenu::BrushCandidate techRawCand{
      .selection = {.mode = BrushPickMode::Raw, .rawItemId = 459u},
      .name = "RAW #459"};
  const auto techRawIcon = MapContextMenu::resolveBrushCandidateIcon(
      techRawCand, BrushPickMode::Raw, ICON_FA_CUBE, iconCtx);
  requireIcon(techRawIcon.indicator == TileIndicatorType::TechInvisibleStair &&
                  !techRawIcon.texture.isValid(),
              "Select RAW on technical item 459 must resolve to TechInvisibleStair badge");

  verifyDoorPreviewAndPrecedence(controller, registry, clientData, iconCtx);
  verifySpawnHeadlessRender(session, spawnPos, controller, techItems, registry);
  std::cout << "[PASS] ContextMenuVisualIconTests\n";
}

} // namespace ContextMenuVisualIconTests
