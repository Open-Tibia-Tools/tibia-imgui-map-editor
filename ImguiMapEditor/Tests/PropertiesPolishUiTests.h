#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Services/Properties/PropertyTypes.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Widgets/Properties/PropertyFormWidgets.h"
#include <cstdint>
#include <imgui.h>
#include <memory>
#include <string>

namespace PropertiesPolishUiTests {

inline void runAll() {
  using namespace MapEditor;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Presentation;
  using namespace MapEditor::Services::Properties;
  using namespace MapEditor::UI;
  using namespace MapEditor::UI::Properties;
  using PropertiesUiTestSupport::MockDocumentSession;
  using PropertiesUiTestSupport::PropertiesTestFixture;
  using PropertiesUiTestSupport::require;
  using TestHarness::runImGuiFrame;
  using TestHarness::ScopedHeadlessImGui;

  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  PropertiesTestFixture fx;
  {
    ItemType pod;
    pod.server_id = 35973;
    pod.client_id = 35973;
    pod.name = "podium of vigour";
    pod.item_type = ItemTypeEnum::Podium;
    fx.cd.getItemTypes().push_back(std::move(pod));
    ItemType sc;
    sc.server_id = 34082;
    sc.client_id = 34082;
    sc.name = "soulcutter";
    sc.weapon_type = WeaponType::Sword;
    sc.classification = 4;
    fx.cd.getItemTypes().push_back(std::move(sc));
    ItemType book;
    book.server_id = 1950;
    book.client_id = 1950;
    book.name = "book";
    book.flags = ItemFlag::CanReadText | ItemFlag::CanWriteText | ItemFlag::Pickupable;
    book.maxTextLen = 512;
    fx.cd.getItemTypes().push_back(std::move(book));
    fx.cd.rebuildItemIndexes();
  }

  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  MockDocumentSession doc(map, &fx.cd);

  const Position pos{10, 10, 7};
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(fx.makeItem(100));
  tile->addItem(fx.makeItem(1650));    // Rotatable chair (1650 <-> 1651)
  tile->addItem(fx.makeItem(2148, 5)); // Stackable gold coin (Count presets)
  tile->addItem(fx.makeItem(35973));   // Podium (3-column layout)
  tile->addItem(fx.makeItem(34082));   // Soulcutter (Forge Classification + Tier)
  tile->addItem(fx.makeItem(1950));    // Book (word-wrap text + status, maxTextLen=512)
  tile->setCreature(std::make_unique<Creature>("Demon", 60, 2, false));

  EntityPropertiesWindow win;
  ConfirmationDialog confirm;
  EntityPropertiesController ctrl;
  auto openTgt = [&](PropertyTarget t) {
    return ctrl.openForTarget(
        t, {.window = &win, .confirm_dialog = &confirm, .map = &map,
            .client_data = &fx.cd, .brushes = &fx.brushes, .session_id = 77,
            .map_mutation_epoch = doc.getMapMutationEpoch(),
            .show_notifications = false});
  };
  auto procCtx = [&]() {
    return EntityPropertiesController::ProcessContext{
        .window = &win, .confirm_dialog = &confirm, .document = &doc,
        .history = &doc, .client_data = &fx.cd, .brushes = &fx.brushes,
        .active_session_id = 77, .show_notifications = false};
  };

  // 1. Hover-only tooltip check: keyboard-focused input with mouse at (0,0) must NOT report hover
  bool hovered_on_focus_only = true;
  ImGui::GetIO().AddMousePosEvent(0.0f, 0.0f);
  runImGuiFrame([&]() {
    ImGui::SetNextWindowPos(ImVec2(200.0f, 200.0f));
    ImGui::Begin("##TooltipHoverTest");
    int32_t v = 0;
    (void)inputIntRange("##FocusedAid", v, 0, 65535, PropertyCommitMode::Buffered,
                        {.tooltip = "Script identifier", .request_focus = true});
    hovered_on_focus_only =
        isLastItemHoveredByMouse(ImGuiHoveredFlags_AllowWhenDisabled);
    ImGui::End();
  });
  require(!hovered_on_focus_only,
          "Polish: keyboard-focused input must never trigger hover-only tooltip when mouse is away");

  // 2. Rotate-to visual picker commit + undo via EntityPropertiesController
  require(openTgt({PropertyTargetKind::Item, pos, tile->getItem(0)->getInstanceId()}),
          "Polish: open rotatable chair");
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  require(ctrl.getItemEdit().server_id == 1650u,
          "Polish: chair server_id initialized");
  ctrl.getItemEditMutable().server_id = 1651u;
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getItem(0)->getServerId() == 1651u &&
              tile->getItem(0)->getType()->name == "wooden chair east",
          "Polish: Rotate-to commit must update server_id and type");
  require(!doc.undo().empty() && tile->getItem(0)->getServerId() == 1650u,
          "Polish: Undo must restore original chair orientation");

  // 3. Stackable Count presets + live header preview + commit
  require(openTgt({PropertyTargetKind::Item, pos, tile->getItem(1)->getInstanceId()}),
          "Polish: open stackable coin");
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  ctrl.getItemEditMutable().count = 50;
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getItem(1)->getCount() == 50u,
          "Polish: stackable Count preset edit must commit cleanly");

  // 4. 3-column Podium + Soulcutter Forge Tier + Word-wrap Text + 4-dir Creature
  require(openTgt({PropertyTargetKind::Item, pos, tile->getItem(2)->getInstanceId()}),
          "Polish: open 3-column Podium");
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  ctrl.handleWindowAction({.cancel_requested = true}, procCtx());

  require(openTgt({PropertyTargetKind::Item, pos, tile->getItem(3)->getInstanceId()}),
          "Polish: open soulcutter (OTBM v4)");
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  ctrl.getItemEditMutable().tier = 3;
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getItem(3)->getTier() == 3u,
          "Polish: soulcutter tier must commit on OTBM v4");

  require(openTgt({PropertyTargetKind::Item, pos, tile->getItem(4)->getInstanceId()}),
          "Polish: open Letter");
  const std::string long_text =
      "A very long single paragraph without explicit line breaks that wraps cleanly inside the viewport.\nSecond line preserved.";
  ctrl.getItemEditMutable().text = long_text;
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getItem(4)->getText() == long_text,
          "Polish: word-wrapped multiline text must preserve exact newlines verbatim");

  require(openTgt({PropertyTargetKind::Creature, pos,
                   tile->getCreature()->getInstanceId()}),
          "Polish: open Creature");
  for (int d = 0; d < 4; ++d) {
    ctrl.getCreatureEditMutable().direction = d;
    runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  }
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getCreature()->direction == 3,
          "Polish: Creature 4-direction selection must commit cleanly");
}

} // namespace PropertiesPolishUiTests
