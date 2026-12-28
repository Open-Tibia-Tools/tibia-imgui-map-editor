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
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/EditHouseDialog.h"
#include "UI/Dialogs/EditTownDialog.h"
#include "UI/Panels/Zones/CanaryZonePanelView.h"
#include "UI/Panels/Zones/TfsZonePanelView.h"
#include "UI/Panels/Zones/ZonePanelRegistry.h"
#include "UI/Windows/Palettes/TownPaletteView.h"
#include "UI/Windows/Palettes/WaypointPaletteView.h"
#include "UI/Windows/Palettes/ZonePaletteView.h"

#include "Tests/TestImGuiHarness.h"
#include <imgui.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace MapEditor::UI {

struct PaletteModalDrainTestAccess {
  static CanaryZonePanelView *resolveCanaryView(const ZonePaletteView &v,
                                                const HardcodedPaletteContext &c) {
    return dynamic_cast<CanaryZonePanelView *>(v.resolveView(c));
  }
  static TfsZonePanelView *resolveTfsView(const ZonePaletteView &v,
                                          const HardcodedPaletteContext &c) {
    return dynamic_cast<TfsZonePanelView *>(v.resolveView(c));
  }
  static IZonePanelView *resolveRawView(const ZonePaletteView &v,
                                        const HardcodedPaletteContext &c) {
    return v.resolveView(c);
  }
  static void openCanaryDeleteConfirm(CanaryZonePanelView &v,
                                      const ZonePanelContext &c, uint16_t id) {
    v.requestDeleteZone(c, id);
  }
  static void openTfsClearConfirm(TfsZonePanelView &v,
                                  const ZonePanelContext &c, uint16_t id) {
    v.requestClearZone(c, id);
  }
  static void openCanaryAddModal(CanaryZonePanelView &v) {
    v.nameModalIsRename_ = false;
    v.nameBuf_[0] = '\0';
    v.shouldOpenNameModal_ = true;
  }
  static void openWaypointAddModal(WaypointPaletteView &v) {
    v.nameModalIsRename_ = false;
    v.nameBuf_[0] = '\0';
    v.shouldOpenNameModal_ = true;
  }
  static EditTownDialog &townEditDialog(TownPaletteView &v) { return v.editDialog_; }
  static void openTownIdWarning(EditTownDialog &d) { d.shouldOpenIdWarning_ = true; }
  static void startTownPick(EditTownDialog &d, Brushes::BrushController *bc,
                            Core::ICanvasModeService *mode = nullptr) {
    d.startPickFromMap(bc, {}, mode);
  }
};

} // namespace MapEditor::UI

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

  UI::ConfirmationDialog dlg;
  dlg.show("Confirm Drain", "Delete entity?", "Delete", true);
  runFrame([&] {
    const auto res = dlg.render();
    requireModal(res == UI::ConfirmationDialog::Result::None && dlg.isOpen() &&
                     ImGui::IsPopupOpen("Confirm Drain") &&
                     ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup),
                 "ConfirmationDialog must be open on ImGui stack after show()");
  });
  dlg.reset();
  runFrame([&] {
    const auto res = dlg.render();
    requireModal(res == UI::ConfirmationDialog::Result::None && !dlg.isOpen() &&
                     !ImGui::IsPopupOpen("Confirm Drain") &&
                     !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup),
                 "ConfirmationDialog::reset() must drain popup on next frame");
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
    requireModal(houseDlg.isOpen() &&
                     ImGui::IsPopupOpen("Edit House###EditHouseDialog"),
                 "EditHouseDialog must be open on ImGui popup stack");
  });
  houseDlg.reset();
  runFrame([&] {
    houseDlg.render(nullptr, nullptr);
    requireModal(!houseDlg.isOpen() &&
                     !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup),
                 "EditHouseDialog::reset() must drain popup off ImGui stack");
  });

  std::cout << "[PASS] Headless ImGui ConfirmationDialog & EditHouseDialog modal drain\n";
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

  auto sharedRegistry = UI::ZonePanelRegistry::createDefault();
  UI::HardcodedPaletteContext canaryCtx{.map = &canaryMap,
                                        .zonePanelRegistry = &sharedRegistry};
  UI::HardcodedPaletteContext nonZoneCtx{.map = nullptr,
                                         .zonePanelRegistry = &sharedRegistry};

  UI::ZonePaletteView win1, win2;
  auto *canary1 = UI::PaletteModalDrainTestAccess::resolveCanaryView(win1, canaryCtx);
  auto *canary2 = UI::PaletteModalDrainTestAccess::resolveCanaryView(win2, canaryCtx);
  requireModal(canary1 != nullptr && canary2 != nullptr && canary1 != canary2,
               "Two ZonePaletteView windows must clone isolated CanaryZonePanelViews");

  auto renderBoth = [&](const UI::HardcodedPaletteContext &ctx, bool &delOpen,
                        bool &addOpen) {
    runFrame([&] {
      ImGui::PushID(1);
      ImGui::PushID("zone");
      win1.renderModals(ctx);
      delOpen = ImGui::IsPopupOpen("Delete Zone");
      addOpen = ImGui::IsPopupOpen("Add Zone###CanaryZoneModal");
      ImGui::PopID();
      ImGui::PopID();

      ImGui::PushID(2);
      ImGui::PushID("zone");
      win2.renderModals(ctx);
      ImGui::PopID();
      ImGui::PopID();
    });
  };

  UI::ZonePanelContext zCtx{.map = &canaryMap};
  UI::PaletteModalDrainTestAccess::openCanaryDeleteConfirm(*canary1, zCtx, 7);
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

  UI::PaletteModalDrainTestAccess::openCanaryAddModal(*canary1);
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
  auto &editDlg = UI::PaletteModalDrainTestAccess::townEditDialog(townView);

  // 1) Open EditTownDialog on Map A -> switch tab -> modal drains off ImGui stack.
  editDlg.openEdit(mapA, 1);
  runFrame([&] {
    townView.renderModals(ctxA);
    requireModal(editDlg.isOpen() && ImGui::IsPopupOpen("Edit Town###EditTownDialog"),
                 "EditTownDialog must be open on Map A");
  });
  townView.onMapSessionChanged();
  bc.initialize(&mapB, &histB, nullptr);
  mode.restoreMapScopedBrushState({}, &mapB);
  runFrame([&] {
    townView.renderModals(ctxB);
    requireModal(!editDlg.isOpen() &&
                     !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup),
                 "EditTownDialog must drain cleanly on tab switch to Map B");
  });

  // 2) Active Pick from Map on Map A -> tab switch -> cancels pick without reopening.
  bc.initialize(&mapA, &histA, nullptr);
  runFrame([&] { townView.renderModals(ctxA); });
  editDlg.openEdit(mapA, 1);
  UI::PaletteModalDrainTestAccess::startTownPick(editDlg, &bc, &mode);
  requireModal(editDlg.isPicking() && bc.isCurrentBrush(bc.getTownTempleBrush()),
               "EditTownDialog pick mode must activate TownTempleBrush");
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
  UI::PaletteModalDrainTestAccess::startTownPick(editDlg, &bc, &mode);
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
  Domain::History::HistoryManager hist;
  UI::EditTownDialog townDlg;
  townDlg.openEdit(map, 1);
  UI::PaletteModalDrainTestAccess::openTownIdWarning(townDlg);
  runFrame([&] {
    townDlg.render(&map, &hist, nullptr, {});
    requireModal(ImGui::IsPopupOpen("Town ID Changed###TownIdWarnDialog"),
                 "TownIdWarnDialog must open on ImGui stack");
  });
  townDlg.reset(nullptr);
  townDlg.openEdit(map, 1);
  runFrame([&] {
    townDlg.render(&map, &hist, nullptr, {});
    requireModal(!ImGui::IsPopupOpen("Town ID Changed###TownIdWarnDialog") &&
                     ImGui::IsPopupOpen("Edit Town###EditTownDialog"),
                 "Immediate openEdit() after reset() must still drain ###TownIdWarnDialog");
  });
  townDlg.reset(nullptr);
  runFrame([&] {
    townDlg.render(nullptr, nullptr, nullptr, {});
    requireModal(!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup),
                 "EditTownDialog must drain cleanly");
  });

  // 2) WaypointPaletteView name modal open -> onMapSessionChanged -> drains ###WpNameModal.
  UI::WaypointPaletteView wpView;
  UI::HardcodedPaletteContext wpCtx{.map = &map, .history = &hist};
  UI::PaletteModalDrainTestAccess::openWaypointAddModal(wpView);
  runFrame([&] {
    wpView.renderModals(wpCtx);
    requireModal(ImGui::IsPopupOpen("Add Waypoint###WpNameModal"),
                 "Waypoint name modal must open on ImGui stack");
  });
  wpView.onMapSessionChanged();
  UI::HardcodedPaletteContext emptyCtx;
  runFrame([&] {
    wpView.renderModals(emptyCtx);
    requireModal(!ImGui::IsPopupOpen("Add Waypoint###WpNameModal") &&
                     !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup),
                 "WaypointPaletteView::onMapSessionChanged() must drain ###WpNameModal");
  });

  // 3) TfsZonePanelView clearConfirm_ open -> non-zone map -> drains "Clear TFS Zone".
  Domain::ChunkedMap tfsMap;
  tfsMap.createNew(64, 64, 1098, 2, 3, 57);
  tfsMap.setFormatProfile(Domain::MapFormatProfile{
      .otbm_version = Domain::OtbmVersion::V3,
      .spawn_mode = Domain::SpawnStorageMode::Unified,
      .zone_system_id = std::string(Domain::ZoneSystems::kTfs)});
  auto tfsStore = std::make_unique<Domain::TfsZoneStore>();
  tfsStore->addZoneId({10, 10, 7}, 3);
  tfsMap.setZoneStore(std::move(tfsStore));

  auto sharedReg = UI::ZonePanelRegistry::createDefault();
  UI::HardcodedPaletteContext tfsCtx{.map = &tfsMap, .zonePanelRegistry = &sharedReg};
  UI::HardcodedPaletteContext nonZoneCtx{.map = nullptr, .zonePanelRegistry = &sharedReg};
  UI::ZonePaletteView tfsWin;
  auto *tfsView = UI::PaletteModalDrainTestAccess::resolveTfsView(tfsWin, tfsCtx);
  requireModal(tfsView != nullptr, "Expected TfsZonePanelView for TFS map");
  UI::ZonePanelContext zCtx{.map = &tfsMap};
  UI::PaletteModalDrainTestAccess::openTfsClearConfirm(*tfsView, zCtx, 3);
  runFrame([&] {
    tfsWin.renderModals(tfsCtx);
    requireModal(ImGui::IsPopupOpen("Clear TFS Zone"),
                 "TfsZonePanelView Clear TFS Zone modal must open on ImGui stack");
  });
  tfsWin.onMapSessionChanged();
  runFrame([&] {
    tfsWin.renderModals(nonZoneCtx);
    requireModal(!ImGui::IsPopupOpen("Clear TFS Zone") &&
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
  auto *v1 = UI::PaletteModalDrainTestAccess::resolveRawView(cw1, customCtx);
  auto *v2 = UI::PaletteModalDrainTestAccess::resolveRawView(cw2, customCtx);
  requireModal(v1 != nullptr && v2 != nullptr && v1 != v2 &&
                   v1 != orig && v2 != orig &&
                   v1->systemId() == "custom_test" &&
                   v2->systemId() == "custom_test",
               "Custom IZonePanelView must produce two independent clones");

  std::cout << "[PASS] TownIdWarn/Waypoint/TFS modal drain & custom ZonePanelRegistry clone\n";
}

} // namespace PaletteModalDrainTestUtil
