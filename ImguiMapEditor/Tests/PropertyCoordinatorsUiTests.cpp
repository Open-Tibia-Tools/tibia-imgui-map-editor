#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Search/FindItemFilter.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/ContainerPickCoordinator.h"
#include "Presentation/Dialogs/TeleportPickCoordinator.h"
#include "Presentation/Dialogs/ValidationWarningQueue.h"
#include "Services/Properties/ContainerEditSession.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Search/ItemCatalogService.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/Search/FindItemDialog.h"
#include "UI/Utils/DragDropUtils.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/Properties/TileStackVisuals.h"
#include "Utils/StackFormat.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services::Properties;
using namespace MapEditor::UI;
using PropertiesUiTestSupport::activateItem;
using PropertiesUiTestSupport::activePopupTitle;
using PropertiesUiTestSupport::activePopupWindow;
using PropertiesUiTestSupport::clickScreenPos;
using PropertiesUiTestSupport::findWindowContaining;
using PropertiesUiTestSupport::MockDocumentSession;
using PropertiesUiTestSupport::pressKey;
using PropertiesUiTestSupport::PropertiesTestFixture;
using PropertiesUiTestSupport::require;
using PropertiesUiTestSupport::sendKey;
using PropertiesUiTestSupport::tapPopupButton;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;

void testConfirmationDialogAndPatternAFooter() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

  // 1. ConfirmationDialog 2/3-button Pattern A + safe Esc + reset() drain
  ConfirmationDialog dlg;
  dlg.show("Invalid Teleport Destination",
           "This teleport leads nowhere, or to a blocking tile.",
           "Save Anyway", false, "Change Destination");

  ConfirmationDialog::Result res = ConfirmationDialog::Result::None;
  auto stepDlg = [&]() {
    runImGuiFrame([&]() {
      if (const auto r = dlg.render();
          r != ConfirmationDialog::Result::None) {
        res = r;
      }
    });
  };
  stepDlg();
  require(res == ConfirmationDialog::Result::None && dlg.isOpen() &&
              activePopupTitle() == "Invalid Teleport Destination",
          "ConfirmationDialog opens on first rendered frame with expected title");

  sendKey(ImGuiKey_Escape, true);
  stepDlg();
  sendKey(ImGuiKey_Escape, false);
  require(res == ConfirmationDialog::Result::Cancelled && !dlg.isOpen(),
          "Esc in ConfirmationDialog returns safe Result::Cancelled");

  res = ConfirmationDialog::Result::None;
  dlg.show("Invalid Teleport Destination",
           "This teleport leads nowhere, or to a blocking tile.",
           "Save Anyway", false, "Change Destination");
  stepDlg();
  tapPopupButton(stepDlg, 1); // 2-button layout: index 1 is Cancel (not ExtraAction)
  require(res == ConfirmationDialog::Result::Cancelled && !dlg.isOpen(),
          "2-button ConfirmationDialog places Cancel at index 1");

  res = ConfirmationDialog::Result::None;
  dlg.show("Duplicate Unique ID", "Unique ID 5000 is already used at (2, 2, 7).",
           "Save Anyway", false, "Cancel", "Go To Conflict");
  stepDlg();
  require(dlg.isOpen() && activePopupTitle() == "Duplicate Unique ID" &&
              res == ConfirmationDialog::Result::None,
          "3-button ConfirmationDialog opens cleanly");

  tapPopupButton(stepDlg, 1); // Middle button: Go To Conflict
  require(res == ConfirmationDialog::Result::ExtraAction && !dlg.isOpen(),
          "Middle button emits Result::ExtraAction and closes popup");

  res = ConfirmationDialog::Result::None;
  dlg.show("Drain Test", "Message", "OK");
  stepDlg();
  dlg.reset();
  stepDlg();
  require(!dlg.isOpen() && res == ConfirmationDialog::Result::None,
          "reset() drains popup cleanly");

  // Long message bounded scroll + optional CTA icon parameter
  std::string long_msg;
  for (int i = 0; i < 40; ++i) {
    long_msg += "Rule replacement summary line " + std::to_string(i) + "\n";
  }
  res = ConfirmationDialog::Result::None;
  dlg.show("Execute Replace", long_msg, "Execute Replace", false, "Cancel", "",
           "P");
  stepDlg();
  require(dlg.isOpen() && activePopupTitle() == "Execute Replace" &&
              findWindowContaining("##ConfirmMessageScroll") != nullptr &&
              res == ConfirmationDialog::Result::None,
          "Long scrollable ConfirmationDialog opens with scroll child");
  sendKey(ImGuiKey_Escape, true);
  stepDlg();
  sendKey(ImGuiKey_Escape, false);
  require(res == ConfirmationDialog::Result::Cancelled && !dlg.isOpen(),
          "Esc dismisses scrollable ConfirmationDialog cleanly");

  res = ConfirmationDialog::Result::None;
  dlg.show("Execute Replace", long_msg, "Execute Replace", false, "Cancel", "",
           "P");
  stepDlg();
  ImGuiWindow *exec_popup = activePopupWindow();
  require(exec_popup != nullptr, "Execute Replace modal popup open");
  activateItem(exec_popup, exec_popup->GetID("P Execute Replace"), stepDlg);
  require(res == ConfirmationDialog::Result::Confirmed && !dlg.isOpen(),
          "Icon-prefixed primary CTA confirms cleanly");

  // 2. Pattern A renderOkCancelFooter: equal-width [OK] [Cancel], ok_disabled
  UI::Utils::OkCancelFooterResult foot_res{};
  bool ok_disabled = false;
  ImVec2 ok_center{}, cancel_center{};
  auto renderFooterWin = [&]() {
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(ImVec2(420.0f, 90.0f), ImGuiCond_Always);
      ImGui::Begin("##PatternAFooterTest", nullptr,
                   ImGuiWindowFlags_NoDecoration);
      foot_res = UI::Utils::renderOkCancelFooter(
          {.ok_label = "Save Changes",
           .cancel_label = "Cancel",
           .ok_disabled = ok_disabled});
      const ImGuiStyle &st = ImGui::GetStyle();
      const float pad_x = st.FramePadding.x * 2.0f + 16.0f;
      const float bw = std::max(
          Config::UI::MODAL_BUTTON_W,
          std::max(ImGui::CalcTextSize("Save Changes").x,
                   ImGui::CalcTextSize("Cancel").x) +
              pad_x);
      const ImVec2 cancel_min = ImGui::GetItemRectMin();
      const ImVec2 cancel_max = ImGui::GetItemRectMax();
      require(std::abs((cancel_max.x - cancel_min.x) - bw) < 0.5f,
              "Pattern A footer Cancel button must match shared cluster width");
      cancel_center = ImVec2((cancel_min.x + cancel_max.x) * 0.5f,
                             (cancel_min.y + cancel_max.y) * 0.5f);
      ok_center = ImVec2(cancel_min.x - st.ItemSpacing.x - bw * 0.5f,
                         cancel_center.y);
      ImGui::End();
    });
  };
  renderFooterWin();
  clickScreenPos(renderFooterWin, ok_center.x, ok_center.y);
  require(foot_res.ok_clicked && !foot_res.cancel_clicked,
          "Pattern A footer left button emits ok_clicked");

  ok_disabled = true;
  renderFooterWin();
  clickScreenPos(renderFooterWin, ok_center.x, ok_center.y);
  require(!foot_res.ok_clicked && !foot_res.cancel_clicked,
          "Pattern A footer with ok_disabled=true blocks OK clicks");
  clickScreenPos(renderFooterWin, cancel_center.x, cancel_center.y);
  require(!foot_res.ok_clicked && foot_res.cancel_clicked,
          "Pattern A footer Cancel button on the right remains clickable");
}

void testValidationWarningQueue() {
  ScopedHeadlessImGui imgui(ImVec2(800.0f, 600.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  ConfirmationDialog dlg;
  ValidationWarningQueue queue;
  ConfirmationDialog::Result last_res = ConfirmationDialog::Result::None;
  auto stepDlg = [&]() {
    runImGuiFrame([&]() {
      if (const auto r = dlg.render(); r != ConfirmationDialog::Result::None) {
        last_res = r;
      }
    });
  };

  const Position conflict_a{3, 4, 7};
  const Position conflict_b{9, 10, 7};
  ValidationResult val;
  val.issues.push_back({.severity = PropertyValidationIssue::Severity::Error,
                        .field = "action_id",
                        .title = "Invalid AID",
                        .message = "ignored by warning queue"});
  val.issues.push_back(
      {.severity = PropertyValidationIssue::Severity::Warning,
       .warning_kind = PropertyValidationIssue::WarningKind::DuplicateUniqueId,
       .field = "unique_id",
       .title = "Duplicate Unique ID",
       .message = "UID conflict",
       .confirm_label = "Save Anyway",
       .cancel_label = "Cancel",
       .conflict_pos = conflict_a});
  val.issues.push_back(
      {.severity = PropertyValidationIssue::Severity::Warning,
       .warning_kind = PropertyValidationIssue::WarningKind::DuplicateDoorId,
       .field = "door_id",
       .title = "Duplicate Door ID",
       .message = "Door conflict",
       .confirm_label = "Save Anyway",
       .cancel_label = "Cancel",
       .conflict_pos = conflict_b});

  require(queue.enqueueWarnings(val, dlg) && queue.hasPending(),
          "ValidationWarningQueue enqueues warnings");
  stepDlg();
  require(dlg.isOpen() && activePopupTitle() == "Duplicate Unique ID",
          "ValidationWarningQueue opens the first warning modal");

  last_res = ConfirmationDialog::Result::None;
  tapPopupButton(stepDlg, 0); // Save Anyway
  require(last_res == ConfirmationDialog::Result::Confirmed && !dlg.isOpen(),
          "Confirming first warning closes popup with Result::Confirmed");
  const auto o1 = queue.handleDialogResult(last_res, dlg);
  stepDlg();
  require(o1.kind == ValidationWarningQueue::OutcomeKind::Advanced &&
              queue.hasPending() && dlg.isOpen() &&
              activePopupTitle() == "Duplicate Door ID",
          "Confirming first warning advances queue to second warning");

  last_res = ConfirmationDialog::Result::None;
  tapPopupButton(stepDlg, 0); // Save Anyway
  const auto o2 = queue.handleDialogResult(last_res, dlg);
  require(o2.kind == ValidationWarningQueue::OutcomeKind::AllConfirmed &&
              !queue.hasPending(),
          "Confirming final warning reports AllConfirmed and clears queue");

  require(queue.enqueueWarnings(val, dlg), "re-enqueue for JumpToConflict");
  stepDlg();
  last_res = ConfirmationDialog::Result::None;
  tapPopupButton(stepDlg, 1); // Middle button: Go To Conflict
  require(last_res == ConfirmationDialog::Result::ExtraAction && !dlg.isOpen(),
          "DuplicateUniqueId modal exposes Go To Conflict at index 1");
  const auto jump = queue.handleDialogResult(last_res, dlg);
  require(jump.kind == ValidationWarningQueue::OutcomeKind::JumpToConflict &&
              jump.conflict_pos == conflict_a && !queue.hasPending(),
          "ExtraAction emits JumpToConflict with exact conflict_pos");

  require(queue.enqueueWarnings(val, dlg), "re-enqueue for Cancel");
  stepDlg();
  last_res = ConfirmationDialog::Result::None;
  pressKey(stepDlg, ImGuiKey_Escape);
  const auto cancel_out = queue.handleDialogResult(last_res, dlg);
  require(cancel_out.kind == ValidationWarningQueue::OutcomeKind::Cancelled &&
              !queue.hasPending(),
          "Cancelled result clears ValidationWarningQueue");
}

void testTeleportAndContainerPickCoordinators() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  MockDocumentSession doc(map, &fx.cd);
  const Position p{5, 5, 7}, dest{8, 9, 7};
  Tile *tile = map.getOrCreateTile(p);
  tile->setGround(fx.makeItem(100));
  auto bp = fx.makeItem(1988);
  bp->addContainerItem(fx.makeItem(1387));
  tile->addItem(std::move(bp));
  const uint64_t bp_id = tile->getItem(0)->getInstanceId();

  // 1. TeleportPickCoordinator: narrow apply & one-shot Esc suppression
  ContainerEditSession sess;
  require(sess.open(map, p, bp_id, &fx.cd.getItemDefinitionStore()) &&
              sess.selectActiveItem({0u}),
          "open container session with teleport child");

  TeleportPickCoordinator tp_coord;
  tp_coord.start(false);
  require(!tp_coord.isPicking(), "start(false) does not activate picking");
  tp_coord.toggle(true);
  require(tp_coord.isPicking(), "toggle(true) activates picking");
  tp_coord.cancelFromHotkey();
  require(!tp_coord.isPicking() && tp_coord.consumeSuppressEscape() &&
              !tp_coord.consumeSuppressEscape(),
          "cancelFromHotkey sets one-shot Esc suppression");

  tp_coord.start(true);
  ItemPropertyEdit edit{};
  edit.action_id = 50; // invalid sibling must NOT be flushed
  ValidationResult tp_val;
  tp_val.issues.push_back(
      {.severity = PropertyValidationIssue::Severity::Error, .field = "action_id"});
  tp_val.issues.push_back({.severity = PropertyValidationIssue::Severity::Error,
                           .field = "teleport_dest"});
  require(tp_coord.applyPickedDestination(dest, true, edit, &sess, tp_val) &&
              !tp_coord.isPicking() && edit.teleport_dest == dest &&
              tp_val.issues.size() == 1u &&
              tp_val.issues[0].field == "action_id" &&
              sess.getItemAt({0u})->getTeleportDestination() != nullptr &&
              *sess.getItemAt({0u})->getTeleportDestination() == dest &&
              sess.getItemAt({0u})->getActionId() == 0u,
          "TeleportPickCoordinator patches only teleport_dest and clears only teleport_dest validation");

  // 2. FindItemDialog only_pickupables=true filtering + ContainerPickCoordinator
  Services::Search::ItemCatalogService catalog;
  UI::Dialogs::FindItemDialog find_dlg;
  Domain::Search::FindItemOpenOptions all_opts{};
  all_opts.window_title = "All Items";
  all_opts.action_set = Domain::Search::FindItemActionSet::ConfirmOnly;
  all_opts.only_pickupables = false;
  all_opts.include_creatures = false;
  find_dlg.open(all_opts);
  runImGuiFrame([&]() {
    (void)find_dlg.render({.client_data = &fx.cd, .catalog_service = &catalog});
  });
  const size_t all_count = find_dlg.filteredIndices().size();
  find_dlg.close();

  ContainerPickCoordinator pick_coord;
  pick_coord.requestDirectContainerPick(
      {.session_id = 96, .pos = p, .container_instance_id = bp_id}, &find_dlg);
  require(find_dlg.isOpen() &&
              pick_coord.ownsPicker(false) &&
              pick_coord.hasDirectPickForSession(96),
          "requestDirectContainerPick opens FindItemDialog with picker ownership");
  runImGuiFrame([&]() {
    (void)find_dlg.render({.client_data = &fx.cd, .catalog_service = &catalog});
  });
  ImGuiWindow *picker_win = findWindowContaining("###FindItemDialog");
  require(picker_win != nullptr &&
              picker_win->LastFrameActive == ImGui::GetCurrentContext()->FrameCount,
          "requestDirectContainerPick renders FindItemDialog window");
  const size_t pick_count = find_dlg.filteredIndices().size();
  require(all_count > pick_count && pick_count > 0u,
          "only_pickupables=true excludes non-pickupable items in FindItemDialog");
  for (const size_t idx : find_dlg.filteredIndices()) {
    const auto &entry = catalog.entries()[idx];
    const ItemType *it = fx.cd.getItemTypeByServerId(entry.server_id);
    require(!entry.is_creature && it != nullptr && it->isPickupable(),
            "every entry under only_pickupables=true must have ItemFlag::Pickupable");
  }
  pick_coord.syncOpenState(false, 99, &find_dlg);
  require(!pick_coord.ownsPicker(false),
          "syncOpenState clears direct pick when active session changes");
  find_dlg.close();
}

void testStackFormatAndTypedDragDrop() {
  // StackFormat normal formatting, null-termination, and truncation
  std::array<char, 16> buf{};
  const std::string_view full =
      MapEditor::Utils::formatToStack(buf, "ID: {}", 12345);
  require(full == "ID: 12345" && buf[full.size()] == '\0',
          "formatToStack must null-terminate normal output");

  std::array<char, 6> tiny{};
  const std::string_view trunc =
      MapEditor::Utils::formatToStack(tiny, "ABCDEFGHIJK");
  require(trunc == "ABCDE" && tiny[5] == '\0',
          "formatToStack must truncate cleanly at N-1 with null terminator");

  // TileStackVisuals zero-allocation stack formatting for names & badges
  {
    PropertiesTestFixture fx;
    auto sw = fx.makeItem(2376);
    sw->setActionId(1200);
    sw->setUniqueId(5000);
    sw->setTier(3);
    std::array<char, 64> name_buf{};
    require(UI::Properties::TileStackVisuals::formatItemName(
                *sw, sw->getType(), name_buf) == "Sword",
            "formatItemName returns ItemType name without copying");
    const std::string_view unnamed =
        UI::Properties::TileStackVisuals::formatItemName(*sw, nullptr,
                                                         name_buf);
    require(unnamed == "Item #2376" && name_buf[unnamed.size()] == '\0',
            "formatItemName formats unnamed item into stack buffer");

    std::array<char, 192> badge_buf{};
    const std::string_view badges =
        UI::Properties::TileStackVisuals::formatItemBadges(*sw, sw->getType(),
                                                           true, badge_buf);
    require(badges == "[GND] AID:1200 UID:5000 T3" &&
                badge_buf[badges.size()] == '\0',
            "formatItemBadges formats all active badge segments into stack buffer");

    std::array<char, 10> tight_buf{};
    const std::string_view tight =
        UI::Properties::TileStackVisuals::formatItemBadges(*sw, sw->getType(),
                                                           true, tight_buf);
    require(tight == "[GND] AID" && tight_buf[tight.size()] == '\0',
            "formatItemBadges truncates cleanly without trailing space or overrun");
  }

  // getActiveTypedPayload<T> & acceptTypedPayload<T> null/wrong-size rejection
  struct SmallPayload {
    uint32_t a = 0;
  };
  struct BigPayload {
    uint64_t a = 0;
    uint64_t b = 0;
  };
  ScopedHeadlessImGui imgui(ImVec2(640.0f, 480.0f));
  runImGuiFrame([&]() {
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(240.0f, 120.0f), ImGuiCond_Always);
    ImGui::Begin("##TypedDDProbe");
    ImGui::Button("DropTarget", ImVec2(120.0f, 40.0f));
    ImGuiContext *g = ImGui::GetCurrentContext();

    bool delivered = true;
    require(UI::Utils::getActiveTypedPayload<SmallPayload>("TEST_DD") == nullptr,
            "getActiveTypedPayload returns nullptr when inactive");

    const SmallPayload src{42u};
    ImGui::SetDragDropPayload("TEST_DD", &src, sizeof(src));
    g->DragDropActive = true;
    g->DragDropPayload.Preview = true;
    g->DragDropPayload.Delivery = true;
    require(UI::Utils::getActiveTypedPayload<SmallPayload>("TEST_DD") != nullptr &&
                UI::Utils::getActiveTypedPayload<SmallPayload>("TEST_DD")->a ==
                    42u &&
                UI::Utils::getActiveTypedPayload<BigPayload>("TEST_DD") ==
                    nullptr,
            "getActiveTypedPayload enforces exact sizeof(T)");

    if (ImGui::BeginDragDropTargetCustom(ImGui::GetCurrentWindow()->InnerRect,
                                         ImGui::GetID("##DDTarget"))) {
      delivered = true;
      require(UI::Utils::acceptTypedPayload<BigPayload>(
                  "TEST_DD", ImGuiDragDropFlags_AcceptPeekOnly, &delivered) ==
                      nullptr &&
                  !delivered,
              "acceptTypedPayload rejects wrong payload size and clears delivery");
      const auto *ok = UI::Utils::acceptTypedPayload<SmallPayload>(
          "TEST_DD", ImGuiDragDropFlags_AcceptPeekOnly, &delivered);
      require(ok != nullptr && ok->a == 42u && delivered,
              "acceptTypedPayload accepts matching payload and reports delivery");
      ImGui::EndDragDropTarget();
    }

    ImGui::SetDragDropPayload("TEST_NULL_DD", nullptr, 0);
    require(UI::Utils::getActiveTypedPayload<SmallPayload>("TEST_NULL_DD") ==
                nullptr,
            "getActiveTypedPayload rejects null-data payload");
    if (ImGui::BeginDragDropTargetCustom(ImGui::GetCurrentWindow()->InnerRect,
                                         ImGui::GetID("##DDTargetNull"))) {
      require(UI::Utils::acceptTypedPayload<SmallPayload>(
                  "TEST_NULL_DD", ImGuiDragDropFlags_AcceptPeekOnly) == nullptr,
              "acceptTypedPayload rejects null-data payload");
      ImGui::EndDragDropTarget();
    }
    g->DragDropActive = false;
    ImGui::End();
  });
}

} // namespace

int main() {
  try {
    testStackFormatAndTypedDragDrop();
    testConfirmationDialogAndPatternAFooter();
    testValidationWarningQueue();
    testTeleportAndContainerPickCoordinators();
    std::cout << "PropertyCoordinatorsUiTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "PropertyCoordinatorsUiTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
