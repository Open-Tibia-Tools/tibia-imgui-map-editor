#pragma once

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "Services/BrushSettingsService.h"
#include "Services/Feedback/FeedbackService.h"
#include "UI/Dialogs/EditHouseDialog.h"
#include "UI/Dialogs/EditTownDialog.h"
#include "UI/Dialogs/FeedbackModalHost.h"
#include "UI/Panels/Zones/CanaryZonePanelView.h"
#include "UI/Panels/Zones/TfsZonePanelView.h"
#include "UI/Panels/Zones/ZonePanelRegistry.h"
#include "UI/Windows/Palettes/TownPaletteView.h"
#include "UI/Windows/Palettes/WaypointPaletteView.h"
#include "UI/Windows/Palettes/ZonePaletteView.h"

#include "Tests/TestImGuiHarness.h"
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace PaletteModalDrainTestUtil {

using namespace MapEditor;

inline void requireModal(bool cond, const std::string &msg) {
  if (!cond) throw std::runtime_error(msg);
}

using ScopedHeadlessImGui = TestHarness::ScopedHeadlessImGui;

template <typename Fn> inline void runFrame(Fn &&fn) {
  TestHarness::runImGuiFrame(std::forward<Fn>(fn));
}

inline void testConfirmationAndEditHouseModalDrain() {
  ScopedHeadlessImGui imgui;

  Services::UserFeedback::FeedbackService feedback;
  UI::FeedbackModalHost modalHost;
  Core::ScopedOwner owner;
  Core::UserFeedback::ChoiceRequest req{};
  req.severity = Core::UserFeedback::Severity::Warning;
  req.title = "Confirm Drain";
  req.message = "Delete entity?";
  req.owner_token = owner.token();
  req.options.push_back({.label = "Delete",
                         .emphasis = Core::UserFeedback::ButtonEmphasis::DestructiveAccent});
  req.options.push_back({.label = "Cancel",
                         .emphasis = Core::UserFeedback::ButtonEmphasis::SubtleDismiss});
  feedback.requestChoice(std::move(req));
  runFrame([&] {
    modalHost.render(feedback);
    requireModal(modalHost.isModalOpen() &&
                     ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup),
                 "FeedbackModalHost must open choice modal on ImGui stack");
  });
  owner.cancelPending();
  runFrame([&] {
    modalHost.render(feedback);
    requireModal(!modalHost.isModalOpen() && !feedback.hasPendingModals() &&
                     !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup),
                 "ScopedOwner::cancelPending() must drain FeedbackModalHost popup on next frame");
  });

  Domain::ChunkedMap map;
  map.createNew(64, 64, 1098, 2, 3, 57);
  auto house = std::make_unique<Domain::House>(1);
  house->name = "Test House";
  map.addHouse(std::move(house));
  Domain::History::HistoryManager hist;

  UI::EditHouseDialog houseDlg;
  houseDlg.open(map, 1);
  runFrame([&] {
    houseDlg.render(&map, &hist);
    ImGuiWindow *w = ImGui::FindWindowByName("Edit House###EditHouseDialog");
    requireModal(houseDlg.isOpen() && w != nullptr && w->Active,
                 "EditHouseDialog must be open as ImGui::Begin work dialog");
  });
  houseDlg.reset();
  runFrame([&] {
    houseDlg.render(nullptr, nullptr);
    ImGuiWindow *w = ImGui::FindWindowByName("Edit House###EditHouseDialog");
    requireModal(!houseDlg.isOpen() && (w == nullptr || !w->Active) &&
                     !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup),
                 "EditHouseDialog::reset() must close cleanly");
  });

  std::cout << "[PASS] Headless ImGui FeedbackModalHost & EditHouseDialog modal drain\n";
}

inline void testTwoWindowZonePaletteIsolatedModalsAndDrain() {
  ScopedHeadlessImGui imgui;

  Domain::ChunkedMap canaryMap;
  canaryMap.createNew(64, 64, 1525, 4, 0, 0);
  canaryMap.setFormatProfile(Domain::MapFormatProfile{
      .otbm_version = Domain::OtbmVersion::V5,
      .spawn_mode = Domain::SpawnStorageMode::SplitMonsterNpc,
      .zone_system_id = std::string(Domain::ZoneSystems::kCanary)});
  canaryMap.setZoneStore(std::make_unique<Domain::CanaryZoneStore>());
  canaryMap.addZone(7, "BossA");

  Services::UserFeedback::FeedbackService feedback;
  UI::FeedbackModalHost modalHost;
  auto sharedRegistry = UI::ZonePanelRegistry::createDefault();
  UI::HardcodedPaletteContext canaryCtx{.map = &canaryMap,
                                        .zonePanelRegistry = &sharedRegistry,
                                        .feedbackSink = &feedback};
  UI::HardcodedPaletteContext nonZoneCtx{.map = nullptr,
                                         .zonePanelRegistry = &sharedRegistry,
                                         .feedbackSink = &feedback};

  UI::ZonePaletteView win1, win2;
  auto *canary1 = dynamic_cast<UI::CanaryZonePanelView *>(win1.resolveView(canaryCtx));
  auto *canary2 = dynamic_cast<UI::CanaryZonePanelView *>(win2.resolveView(canaryCtx));
  requireModal(canary1 != nullptr && canary2 != nullptr && canary1 != canary2,
               "Two ZonePaletteView windows must clone isolated CanaryZonePanelViews");

  auto renderBoth = [&](const UI::HardcodedPaletteContext &ctx, bool &delOpen,
                        bool &addOpen) {
    runFrame([&] {
      ImGui::PushID(1);
      ImGui::PushID("zone");
      win1.renderModals(ctx);
      {
        ImGuiWindow *zw = ImGui::FindWindowByName("Add Zone###CanaryZoneModal");
        addOpen = (zw != nullptr && zw->Active);
      }
      ImGui::PopID();
      ImGui::PopID();

      ImGui::PushID(2);
      ImGui::PushID("zone");
      win2.renderModals(ctx);
      ImGui::PopID();
      ImGui::PopID();

      modalHost.render(feedback);
      const auto front = feedback.frontModal();
      delOpen = modalHost.isModalOpen() && front != nullptr &&
                front->title == "Delete Zone";
    });
  };

  UI::ZonePanelContext zCtx{.map = &canaryMap, .feedbackSink = &feedback};
  canary1->requestDeleteZone(zCtx, 7);
  bool delOpen = false, addOpen = false;
  renderBoth(canaryCtx, delOpen, addOpen);
  requireModal(delOpen, "Window #1 Delete Zone modal must open on frame 1");
  renderBoth(canaryCtx, delOpen, addOpen);
  requireModal(delOpen, "Window #2 modals must NOT close Window #1 Delete Zone");

  win1.onMapSessionChanged();
  win2.onMapSessionChanged();
  renderBoth(nonZoneCtx, delOpen, addOpen);
  requireModal(!delOpen, "Delete Zone modal must drain on non-zone map");
  runFrame([&] {
    requireModal(!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup),
                 "No popup may remain stranded after Delete Zone drain");
  });

  canary1->openAddZoneModal();
  renderBoth(canaryCtx, delOpen, addOpen);
  requireModal(addOpen, "Window #1 Add Zone modal must open on frame 1");
  renderBoth(canaryCtx, delOpen, addOpen);
  requireModal(addOpen, "Window #2 modals must NOT close Window #1 Add Zone");

  win1.onMapSessionChanged();
  win2.onMapSessionChanged();
  renderBoth(nonZoneCtx, delOpen, addOpen);
  requireModal(!addOpen, "Add Zone modal must drain on non-zone map");
  runFrame([&] {
    requireModal(!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup),
                 "No popup may remain stranded after Add Zone drain");
  });

  std::cout << "[PASS] 2-window ZonePaletteView isolated modals & non-zone drain\n";
}

inline void testTownEditDialogPickResetNoReopenOnMapB() {
  ScopedHeadlessImGui imgui;

  Domain::ChunkedMap mapA, mapB;
  mapA.createNew(64, 64, 1098, 2, 3, 57);
  mapA.addTown(1, "Thais", {10, 10, 7});
  mapB.createNew(64, 64, 1098, 2, 3, 57);

  Domain::History::HistoryManager histA, histB;
  Brushes::BrushRegistry reg;
  Services::BrushSettingsService settings;
  Brushes::BrushController bc;
  bc.setBrushRegistry(&reg);
  bc.setBrushSettingsService(&settings);
  bc.initialize(&mapA, &histA, nullptr);
  AppLogic::CanvasModeCoordinator mode(bc);

  UI::HardcodedPaletteContext ctxA{.map = &mapA,
                                   .history = &histA,
                                   .brushController = &bc,
                                   .modeCoordinator = &mode};
  UI::HardcodedPaletteContext ctxB{.map = &mapB,
                                   .history = &histB,
                                   .brushController = &bc,
                                   .modeCoordinator = &mode};

  UI::TownPaletteView townView;
  auto &editDlg = townView.getEditDialog();

  // 1) Open EditTownDialog on Map A -> switch tab -> dialog closes cleanly.
  editDlg.openEdit(mapA, 1);
  runFrame([&] {
    townView.renderModals(ctxA);
    ImGuiWindow *tw = ImGui::FindWindowByName("Edit Town###EditTownDialog");
    requireModal(editDlg.isOpen() && tw != nullptr && tw->Active,
                 "EditTownDialog must be open on Map A");
  });
  townView.onMapSessionChanged();
  bc.initialize(&mapB, &histB, nullptr);
  mode.restoreMapScopedBrushState({}, &mapB);
  runFrame([&] {
    townView.renderModals(ctxB);
    ImGuiWindow *tw = ImGui::FindWindowByName("Edit Town###EditTownDialog");
    requireModal(!editDlg.isOpen() && (tw == nullptr || !tw->Active) &&
                     !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup),
                 "EditTownDialog must close cleanly on tab switch to Map B");
  });

  // 2) Active Pick from Map on Map A -> renders shared PickModeBanner -> tab switch cancels without reopening.
  bc.initialize(&mapA, &histA, nullptr);
  runFrame([&] { townView.renderModals(ctxA); });
  editDlg.openEdit(mapA, 1);
  editDlg.startPickFromMap(&bc, &mode);
  requireModal(editDlg.isPicking() && bc.isCurrentBrush(bc.getTownTempleBrush()),
               "EditTownDialog pick mode must activate TownTempleBrush");
  runFrame([&] {
    townView.renderModals(ctxA);
    ImGuiWindow *banner = ImGui::FindWindowByName("##TownTemplePickBanner");
    requireModal(banner != nullptr && banner->Active,
                 "EditTownDialog pick mode must render shared ##TownTemplePickBanner");
  });
  townView.onMapSessionChanged();
  bc.initialize(&mapB, &histB, nullptr);
  mode.restoreMapScopedBrushState({}, &mapB);
  requireModal(!editDlg.isPicking() && !editDlg.isOpen() && !bc.hasBrush(),
               "Tab switch must cancel active Pick from Map and clear TownTempleBrush");
  runFrame([&] {
    townView.renderModals(ctxB);
    requireModal(!editDlg.isOpen() &&
                     !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup),
                 "Cancelled Pick from Map must NOT reopen EditTownDialog on Map B");
  });

  // 3) Stale cancel callback after reset(nullptr) blocked by pickGeneration_.
  bc.initialize(&mapA, &histA, nullptr);
  editDlg.openEdit(mapA, 1);
  editDlg.startPickFromMap(&bc, &mode);
  editDlg.reset(nullptr);
  bc.initialize(&mapB, &histB, nullptr);
  mode.restoreMapScopedBrushState({}, &mapB);
  runFrame([&] {
    townView.renderModals(ctxB);
    requireModal(!editDlg.isOpen() && !editDlg.isPicking() &&
                     !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup),
                 "Stale pick cancel after reset(nullptr) must NOT reopen EditTownDialog");
  });

  std::cout << "[PASS] EditTownDialog Pick from Map reset & no-reopen on Map B\n";
}

inline void testRemainingModalsAndCustomZoneClone() {
  ScopedHeadlessImGui imgui;

  // 1) TownIdWarnDialog open -> reset -> immediate openEdit -> drains ###TownIdWarnDialog.
  Domain::ChunkedMap map;
  map.createNew(64, 64, 1098, 2, 3, 57);
  map.addTown(1, "Thais", {10, 10, 7});
  {
    auto house = std::make_unique<Domain::House>(10);
    house->name = "Thais Flat";
    house->town_id = 1;
    map.addHouse(std::move(house));
  }
  Domain::History::HistoryManager hist;
  UI::EditTownDialog townDlg;
  townDlg.openEdit(map, 1);
  townDlg.setEditId(2);
  runFrame([&] { (void)townDlg.render(&map, &hist, nullptr); });
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
  runFrame([&] { (void)townDlg.render(&map, &hist, nullptr); });
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
  runFrame([&] {
    (void)townDlg.render(&map, &hist, nullptr);
    ImGuiWindow *ww = ImGui::FindWindowByName("Town ID Changed###TownIdWarnDialog");
    requireModal(ww != nullptr && ww->Active,
                 "TownIdWarnDialog must open as ImGui::Begin dialog");
  });
  townDlg.reset(nullptr);
  townDlg.openEdit(map, 1);
  runFrame([&] {
    (void)townDlg.render(&map, &hist, nullptr);
    ImGuiWindow *ww = ImGui::FindWindowByName("Town ID Changed###TownIdWarnDialog");
    ImGuiWindow *ew = ImGui::FindWindowByName("Edit Town###EditTownDialog");
    requireModal((ww == nullptr || !ww->Active) && ew != nullptr && ew->Active,
                 "Immediate openEdit() after reset() must close ###TownIdWarnDialog");
  });
  townDlg.reset(nullptr);
  runFrame([&] {
    (void)townDlg.render(nullptr, nullptr, nullptr);
    ImGuiWindow *ew = ImGui::FindWindowByName("Edit Town###EditTownDialog");
    requireModal((ew == nullptr || !ew->Active) &&
                     !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup),
                 "EditTownDialog must close cleanly");
  });

  // 2) WaypointPaletteView name dialog open -> onMapSessionChanged -> closes ###WpNameModal.
  UI::WaypointPaletteView wpView;
  UI::HardcodedPaletteContext wpCtx{.map = &map, .history = &hist};
  wpView.openAddWaypointModal();
  runFrame([&] {
    wpView.renderModals(wpCtx);
    ImGuiWindow *wpw = ImGui::FindWindowByName("Add Waypoint###WpNameModal");
    requireModal(wpw != nullptr && wpw->Active,
                 "Waypoint name dialog must open as ImGui::Begin dialog");
  });
  wpView.onMapSessionChanged();
  UI::HardcodedPaletteContext emptyCtx;
  runFrame([&] {
    wpView.renderModals(emptyCtx);
    ImGuiWindow *wpw = ImGui::FindWindowByName("Add Waypoint###WpNameModal");
    requireModal((wpw == nullptr || !wpw->Active) &&
                     !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup),
                 "WaypointPaletteView::onMapSessionChanged() must close ###WpNameModal");
  });

  // 3) TfsZonePanelView Clear TFS Zone choice -> destructive emphasis + drain on non-zone map.
  Domain::ChunkedMap tfsMap;
  tfsMap.createNew(64, 64, 1098, 2, 3, 57);
  tfsMap.setFormatProfile(Domain::MapFormatProfile{
      .otbm_version = Domain::OtbmVersion::V3,
      .spawn_mode = Domain::SpawnStorageMode::Unified,
      .zone_system_id = std::string(Domain::ZoneSystems::kTfs)});
  auto tfsStore = std::make_unique<Domain::TfsZoneStore>();
  tfsStore->addZoneId({10, 10, 7}, 3);
  tfsMap.setZoneStore(std::move(tfsStore));

  Services::UserFeedback::FeedbackService tfsFeedback;
  UI::FeedbackModalHost tfsModalHost;
  auto sharedReg = UI::ZonePanelRegistry::createDefault();
  UI::HardcodedPaletteContext tfsCtx{.map = &tfsMap,
                                     .zonePanelRegistry = &sharedReg,
                                     .feedbackSink = &tfsFeedback};
  UI::HardcodedPaletteContext nonZoneCtx{.map = nullptr,
                                         .zonePanelRegistry = &sharedReg,
                                         .feedbackSink = &tfsFeedback};
  UI::ZonePaletteView tfsWin;
  auto *tfsView = dynamic_cast<UI::TfsZonePanelView *>(tfsWin.resolveView(tfsCtx));
  requireModal(tfsView != nullptr, "Expected TfsZonePanelView for TFS map");
  UI::ZonePanelContext zCtx{.map = &tfsMap, .feedbackSink = &tfsFeedback};
  tfsView->requestClearZone(zCtx, 3);
  runFrame([&] {
    tfsWin.renderModals(tfsCtx);
    tfsModalHost.render(tfsFeedback);
    const auto front = tfsFeedback.frontModal();
    requireModal(
        tfsModalHost.isModalOpen() && front != nullptr &&
            front->title == "Clear TFS Zone" && front->options.size() == 2u &&
            front->options[0].emphasis ==
                Core::UserFeedback::ButtonEmphasis::DestructiveAccent,
        "TfsZonePanelView Clear TFS Zone modal must open with DestructiveAccent");
  });
  tfsWin.onMapSessionChanged();
  runFrame([&] {
    tfsWin.renderModals(nonZoneCtx);
    tfsModalHost.render(tfsFeedback);
    requireModal(!tfsModalHost.isModalOpen() && !tfsFeedback.hasPendingModals() &&
                     !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup),
                 "TfsZonePanelView Clear TFS Zone modal must drain on non-zone map");
  });

  // 4) Custom IZonePanelView subclass cloned via ZonePanelRegistry::clone().
  struct DummyCustomZoneView final : public UI::IZonePanelView {
    std::string_view systemId() const noexcept override { return "custom_test"; }
    std::string_view displayName() const noexcept override { return "Custom"; }
    std::unique_ptr<IZonePanelView> clone() const override {
      return std::make_unique<DummyCustomZoneView>();
    }
    void renderControls(const UI::ZonePanelContext &, uint16_t &) override {}
    void renderBody(const UI::ZonePanelContext &, uint16_t &) override {}
  };
  UI::ZonePanelRegistry customReg;
  customReg.registerView(std::make_unique<DummyCustomZoneView>());
  Domain::ChunkedMap customMap;
  customMap.createNew(64, 64, 1098, 2, 3, 57);
  customMap.setFormatProfile(Domain::MapFormatProfile{
      .otbm_version = Domain::OtbmVersion::V3,
      .spawn_mode = Domain::SpawnStorageMode::Unified,
      .zone_system_id = "custom_test"});
  UI::HardcodedPaletteContext customCtx{.map = &customMap,
                                        .zonePanelRegistry = &customReg};
  UI::ZonePaletteView cw1, cw2;
  auto *orig = customReg.find("custom_test");
  auto *v1 = cw1.resolveView(customCtx);
  auto *v2 = cw2.resolveView(customCtx);
  requireModal(v1 != nullptr && v2 != nullptr && v1 != v2 &&
                   v1 != orig && v2 != orig &&
                   v1->systemId() == "custom_test" &&
                   v2->systemId() == "custom_test",
               "Custom IZonePanelView must produce two independent clones");

  std::cout << "[PASS] TownIdWarn/Waypoint/TFS modal drain & custom ZonePanelRegistry clone\n";
}

} // namespace PaletteModalDrainTestUtil
