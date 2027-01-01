#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Search/FindItemFilter.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/ContainerPickCoordinator.h"
#include "Presentation/Dialogs/TeleportPickCoordinator.h"
#include "Presentation/Dialogs/ValidationWarningQueue.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/Properties/ContainerEditSession.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Search/ItemCatalogService.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Dialogs/FeedbackModalHost.h"
#include "UI/Dialogs/Search/FindItemDialog.h"
#include "UI/Utils/DragDropUtils.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/PickModeBanner.h"
#include "UI/Widgets/Properties/TileStackVisuals.h"
#include "Utils/StackFormat.h"
#include "Tests/TestEntry.h"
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
using PropertiesUiTestSupport::clickScreenPos;
using PropertiesUiTestSupport::findWindowContaining;
using PropertiesUiTestSupport::MockDocumentSession;
using PropertiesUiTestSupport::pressKey;
using PropertiesUiTestSupport::PropertiesTestFixture;
using PropertiesUiTestSupport::require;
using PropertiesUiTestSupport::tapPopupButton;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;

void testFeedbackChoiceModalPickBannerAndPatternAFooter() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

  // 1. FeedbackModalHost 2/3-button Pattern A + safe Esc + ScopedOwner drain
  Services::UserFeedback::FeedbackService feedback;
  FeedbackModalHost host;
  auto stepHost = [&]() { runImGuiFrame([&]() { host.render(feedback); }); };

  int chosen = -1;
  bool escaped = false;
  auto enqueue2Btn = [&]() {
    chosen = -1;
    escaped = false;
    Core::UserFeedback::ChoiceRequest req{};
    req.severity = Core::UserFeedback::Severity::Warning;
    req.title = "Invalid Teleport Destination";
    req.message = "This teleport leads nowhere, or to a blocking tile.";
    req.options.push_back({.label = "Save Anyway",
                           .emphasis = Core::UserFeedback::ButtonEmphasis::PrimaryAccent,
                           .on_selected = [&]() { chosen = 0; }});
    req.options.push_back({.label = "Change Destination",
                           .emphasis = Core::UserFeedback::ButtonEmphasis::SubtleDismiss,
                           .on_selected = [&]() { chosen = 1; }});
    req.on_escape = [&]() { escaped = true; };
    feedback.requestChoice(std::move(req));
  };

  enqueue2Btn();
  stepHost();
  require(host.isModalOpen() && feedback.frontModal() != nullptr &&
              feedback.frontModal()->title == "Invalid Teleport Destination",
          "FeedbackModalHost opens on first rendered frame with expected title");
  pressKey(stepHost, ImGuiKey_Escape);
  require(escaped && chosen == -1 && !host.isModalOpen(),
          "Esc in FeedbackModalHost invokes safe on_escape");

  enqueue2Btn();
  stepHost();
  tapPopupButton(stepHost, 1);
  require(chosen == 1 && !host.isModalOpen(),
          "2-button Choice modal places Cancel/Dismiss at index 1");

  // 3-button Choice modal + ScopedOwner::cancelPending() drain
  {
    Core::ScopedOwner owner;
    chosen = -1;
    Core::UserFeedback::ChoiceRequest req{};
    req.severity = Core::UserFeedback::Severity::Warning;
    req.title = "Duplicate Unique ID";
    req.message = "Unique ID 5000 is already used at (2, 2, 7).";
    req.owner_token = owner.token();
    req.options.push_back({.label = "Save Anyway",
                           .emphasis = Core::UserFeedback::ButtonEmphasis::PrimaryAccent,
                           .on_selected = [&]() { chosen = 0; }});
    req.options.push_back({.label = "Go To Conflict",
                           .emphasis = Core::UserFeedback::ButtonEmphasis::SecondaryNeutral,
                           .on_selected = [&]() { chosen = 1; }});
    req.options.push_back({.label = "Cancel",
                           .emphasis = Core::UserFeedback::ButtonEmphasis::SubtleDismiss,
                           .on_selected = [&]() { chosen = 2; }});
    feedback.requestChoice(std::move(req));
    stepHost();
    tapPopupButton(stepHost, 1);
    require(chosen == 1 && !host.isModalOpen(),
            "Middle option emits callback at index 1 and closes popup");

    chosen = -1;
    Core::UserFeedback::ChoiceRequest drain_req{};
    drain_req.title = "Drain Test";
    drain_req.message = "Message";
    drain_req.owner_token = owner.token();
    drain_req.options.push_back({.label = "OK", .on_selected = [&]() { chosen = 0; }});
    feedback.requestChoice(std::move(drain_req));
    stepHost();
    require(host.isModalOpen(), "Drain Test modal opens");
    owner.cancelPending();
    stepHost();
    require(!host.isModalOpen() && chosen == -1,
            "ScopedOwner::cancelPending() drains popup cleanly without firing callback");
  }

  // 2. Shared PickModeBanner: renders once per frame (dedup), Esc cancels
  bool banner_cancel = false;
  auto stepBanner = [&]() {
    runImGuiFrame([&]() {
      const bool c1 = UI::Widgets::renderPickModeBanner({
          .window_id = "##UnitPickBanner",
          .prompt = "Pick Temple Position: Click any ground tile",
      });
      const bool c2 = UI::Widgets::renderPickModeBanner({
          .window_id = "##UnitPickBanner",
          .prompt = "Duplicate call same frame must be skipped",
      });
      banner_cancel = banner_cancel || c1 || c2;
    });
  };
  stepBanner();
  require(!banner_cancel && findWindowContaining("##UnitPickBanner") != nullptr,
          "PickModeBanner renders top-center floating window");
  pressKey(stepBanner, ImGuiKey_Escape);
  require(banner_cancel, "Esc cancels PickModeBanner when no popup is open");

  // 3. Pattern A renderPatternAFooter: equal-width [OK] [Cancel], ok_disabled
  int foot_clicked = -1;
  bool ok_disabled = false;
  ImVec2 ok_center{}, cancel_center{};
  auto renderFooterWin = [&]() {
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(ImVec2(420.0f, 90.0f), ImGuiCond_Always);
      ImGui::Begin("##PatternAFooterTest", nullptr,
                   ImGuiWindowFlags_NoDecoration);
      const std::array<UI::Utils::ModalButtonSpec, 2> specs{{
          {.label = "Save Changes",
           .emphasis = UI::Utils::ModalButtonEmphasis::PrimaryAccent,
           .disabled = ok_disabled},
          {.label = "Cancel",
           .emphasis = UI::Utils::ModalButtonEmphasis::SubtleDismiss},
      }};
      foot_clicked = UI::Utils::renderPatternAFooter(
          specs, nullptr, Config::UI::MODAL_BUTTON_W);
      const ImGuiStyle &st = ImGui::GetStyle();
      const float pad_x = st.FramePadding.x * 2.0f + 16.0f;
      const float bw = std::ceil(std::max(
          Config::UI::MODAL_BUTTON_W,
          std::max(ImGui::CalcTextSize("Save Changes").x,
                   ImGui::CalcTextSize("Cancel").x) +
              pad_x));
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
  require(foot_clicked == 0,
          "Pattern A footer left button emits index 0");

  ok_disabled = true;
  renderFooterWin();
  clickScreenPos(renderFooterWin, ok_center.x, ok_center.y);
  require(foot_clicked == -1,
          "Pattern A footer with ok_disabled=true blocks OK clicks");
  clickScreenPos(renderFooterWin, cancel_center.x, cancel_center.y);
  require(foot_clicked == 1,
          "Pattern A footer Cancel button on the right remains clickable");
}

void testValidationWarningQueue() {
  ScopedHeadlessImGui imgui(ImVec2(800.0f, 600.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  Services::UserFeedback::FeedbackService feedback;
  FeedbackModalHost host;
  ValidationWarningQueue queue;
  ValidationWarningQueue::Outcome last_outcome{};
  auto stepHost = [&]() { runImGuiFrame([&]() { host.render(feedback); }); };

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

  auto enqueueAll = [&]() {
    last_outcome = {};
    return queue.enqueueWarnings(
        val, ValidationWarningQueue::EnqueueContext{
                 .feedback = &feedback,
                 .source = "Properties",
                 .on_outcome = [&](const ValidationWarningQueue::Outcome &o) {
                   last_outcome = o;
                 },
             });
  };

  require(enqueueAll() && queue.hasPending(),
          "ValidationWarningQueue enqueues warnings");
  stepHost();
  require(host.isModalOpen() && feedback.frontModal() != nullptr &&
              feedback.frontModal()->title == "Duplicate Unique ID",
          "ValidationWarningQueue opens the first warning modal");

  tapPopupButton(stepHost, 0); // Save Anyway -> advances to second warning
  stepHost();
  require(last_outcome.kind == ValidationWarningQueue::OutcomeKind::Advanced &&
              queue.hasPending() && host.isModalOpen() &&
              feedback.frontModal() != nullptr &&
              feedback.frontModal()->title == "Duplicate Door ID",
          "Confirming first warning advances queue to second warning");

  tapPopupButton(stepHost, 0); // Save Anyway -> AllConfirmed
  require(
      last_outcome.kind == ValidationWarningQueue::OutcomeKind::AllConfirmed &&
          !queue.hasPending() && !host.isModalOpen(),
      "Confirming final warning reports AllConfirmed and clears queue");

  require(enqueueAll(), "re-enqueue for JumpToConflict");
  stepHost();
  tapPopupButton(stepHost, 1); // Middle button: Go To Conflict
  require(
      last_outcome.kind == ValidationWarningQueue::OutcomeKind::JumpToConflict &&
          last_outcome.conflict_pos == conflict_a && !queue.hasPending() &&
          !host.isModalOpen(),
      "Middle button emits JumpToConflict with exact conflict_pos");

  require(enqueueAll(), "re-enqueue for Cancel");
  stepHost();
  pressKey(stepHost, ImGuiKey_Escape);
  require(last_outcome.kind == ValidationWarningQueue::OutcomeKind::Cancelled &&
              !queue.hasPending() && !host.isModalOpen(),
          "Esc emits Cancelled and clears ValidationWarningQueue");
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

TME_TEST_MAIN(PropertyCoordinatorsUiTests) {
  try {
    testStackFormatAndTypedDragDrop();
    testFeedbackChoiceModalPickBannerAndPatternAFooter();
    testValidationWarningQueue();
    testTeleportAndContainerPickCoordinators();
    std::cout << "PropertyCoordinatorsUiTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "PropertyCoordinatorsUiTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
