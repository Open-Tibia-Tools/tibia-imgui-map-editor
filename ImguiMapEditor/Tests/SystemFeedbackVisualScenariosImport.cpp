#include "Tests/SystemFeedbackVisualCommon.h"
#include "Tests/TestTempDir.h"

#include "Application/MapTabManager.h"
#include "Core/ThemeType.h"
#include "Domain/Position.h"
#include "Presentation/Dialogs/ImportMapController.h"
#include "Presentation/Dialogs/MapPropertiesController.h"
#include "Presentation/StatusBar.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/MapMergeService.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "UI/Dialogs/FeedbackModalHost.h"
#include "UI/Dialogs/Import/ImportMapDialog.h"
#include "UI/Dialogs/Import/ImportMonstersDialog.h"
#include "UI/Dialogs/Properties/MapPropertiesDialog.h"
#include "Utils/PathUtf8.h"

#include <array>
#include <filesystem>
#include <fstream>
#include <imgui.h>
#include <imgui_internal.h>
#include <string>
#include <string_view>
#include <utility>

namespace SystemFeedbackVisual {
namespace {

using namespace MapEditor;
using namespace MapEditor::Services::UserFeedback;

void writeSmallFile(const std::filesystem::path &path,
                    std::string_view content) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

void captureScenario13ImportMapOverwriteBanner(CaptureEnv &env) {
  TestHarness::ScopedTempDir tmp("tme_visual_import_map");
  const auto dummy_otbm = tmp.path / "thais_district.otbm";
  writeSmallFile(dummy_otbm, "OTBM");

  for (const auto &[theme, filename] :
       std::array<std::pair<ThemeType, std::string_view>, 2>{
           {{ThemeType::DocumentDark, "13_import_map_overwrite_banner.png"},
            {ThemeType::DocumentLight,
             "13_import_map_overwrite_banner_light.png"}}}) {
    env.imgui.applyTheme(theme, 1.0f);
    UI::ImportMapDialog dialog;
    dialog.show();
    UI::ImportMapDialog::ImportOptions opts = dialog.getOptions();
    require(opts.offset == Domain::Position(0, 0, 0),
            "Scenario #13: ImportMapDialog default offset must be (0, 0, 0)");
    opts.source_path = dummy_otbm;
    opts.overwrite_existing = true;
    opts.house_mode = Services::ImportBehavior::SmartMerge;
    opts.town_mode = Services::ImportBehavior::SmartMerge;
    opts.spawn_mode = Services::SpawnImportBehavior::Merge;
    opts.create_backup_snapshot = true;
    dialog.setOptions(opts);

    ImRect modal_rect{};
    std::string rendered_text;
    const auto rgba = env.imgui.runWarmupFrames(
        env.gpu.device, env.gpu.staging, env.frame_ctx, env.target,
        kWarmupFrames, [&](int frame) {
          if (frame == kWarmupFrames - 1) {
            ImGui::LogToBuffer(0);
          }
          (void)dialog.render();
          if (frame == kWarmupFrames - 1 && GImGui && GImGui->LogEnabled) {
            rendered_text.assign(GImGui->LogBuffer.begin(),
                                 GImGui->LogBuffer.end());
            ImGui::LogFinish();
          }
          if (ImGuiWindow *win =
                  PropertiesUiTestSupport::findWindowContaining("###ImportMapDialog")) {
            modal_rect = win->Rect();
          }
        });
    require(dialog.isOpen() &&
                dialog.getOptions().offset == Domain::Position(0, 0, 0) &&
                dialog.getOptions().overwrite_existing,
            "Scenario #13: ImportMapDialog must stay open with offset (0,0,0) and overwrite enabled");
    require(rendered_text.find("Overwrite Mode Enabled") != std::string::npos &&
                rendered_text.find("Existing tiles, stacked items") !=
                    std::string::npos,
            "Scenario #13: ImportMapDialog must render warning FeedbackBanner when overwrite mode is enabled");
    require(modal_rect.GetWidth() > 420.0f &&
                modal_rect.Max.x <= static_cast<float>(kShotWidth) + 1.0f &&
                modal_rect.Max.y <= static_cast<float>(kShotHeight) + 1.0f,
            "Scenario #13: ImportMapDialog must fit cleanly inside viewport");
    env.save(filename, rgba);
  }
}

void captureScenario14ImportMapOobChoice(CaptureEnv &env) {
  env.imgui.applyTheme(ThemeType::DocumentDark, 1.0f);

  Domain::ChunkedMap target_map;
  target_map.createNew(2048, 2048, 1525);
  Domain::ChunkedMap source_map;
  source_map.createNew(4096, 4096, 1525);
  for (int x = 100; x < 110; ++x) {
    (void)source_map.getOrCreateTile(x, 100, 7);
  }
  for (int x = 3000; x < 3040; ++x) {
    (void)source_map.getOrCreateTile(x, 2800, 7);
  }
  const auto bounds = Services::MapMergeService::analyzeBounds(
      target_map, source_map, Domain::Position{0, 0, 0});
  require(bounds.can_expand_to_fit && bounds.oob_xy_expandable_tiles == 40u &&
              bounds.in_bounds_tiles == 10u,
          "Scenario #14: Real MapMergeService::analyzeBounds mismatch");

  FeedbackService feedback;
  feedback.requestChoice(
      Presentation::ImportMapController::buildOutOfBoundsChoiceRequest(
          target_map.getWidth(), target_map.getHeight(), bounds, []() {},
          []() {}, []() {}));

  UI::FeedbackModalHost host;
  ImRect modal_rect{};
  const auto rgba = env.imgui.runWarmupFrames(
      env.gpu.device, env.gpu.staging, env.frame_ctx, env.target,
      kWarmupFrames, [&](int) {
        host.render(feedback, nullptr);
        if (ImGuiWindow *popup = ImGui::GetTopMostAndVisiblePopupModal()) {
          modal_rect = popup->Rect();
        }
      });
  const auto front = feedback.frontModal();
  require(host.isModalOpen() && front != nullptr &&
              front->title == "Imported Tiles Out of Bounds" &&
              front->options.size() == 3u,
          "Scenario #14: OOB choice modal must expose [Expand Map] [Skip Out-of-Bounds] [Cancel]");
  require(modal_rect.GetWidth() > 420.0f &&
              modal_rect.Max.x <= static_cast<float>(kShotWidth) + 1.0f &&
              modal_rect.Max.y <= static_cast<float>(kShotHeight) + 1.0f,
          "Scenario #14: OOB choice modal must fit without button clipping");
  env.save("14_import_map_oob_choice.png", rgba);
  feedback.cancelAllPendingModals();
  (void)env.imgui.runWarmupFrames(
      env.gpu.device, env.gpu.staging, env.frame_ctx, env.target, 1,
      [&](int) { host.render(feedback, nullptr); });
}

void captureScenario15ImportMonstersReplaceWarn(CaptureEnv &env) {
  TestHarness::ScopedTempDir tmp("tme_visual_import_monsters");
  const auto dummy_spawns = tmp.path / "world-spawn.xml";
  writeSmallFile(dummy_spawns, "<spawns></spawns>\n");

  env.imgui.applyTheme(ThemeType::DocumentDark, 1.0f);
  UI::ImportMonstersDialog dialog;
  dialog.show();
  UI::ImportMonstersDialog::ImportOptions opts;
  opts.source_path = dummy_spawns;
  opts.import_mode = UI::ImportMonstersDialog::ImportMode::Spawns;
  opts.merge_mode = UI::ImportMonstersDialog::MergeMode::ReplaceAll;
  dialog.setOptions(opts);

  ImRect modal_rect{};
  std::string rendered_text;
  const auto rgba = env.imgui.runWarmupFrames(
      env.gpu.device, env.gpu.staging, env.frame_ctx, env.target,
      kWarmupFrames, [&](int frame) {
        if (frame == kWarmupFrames - 1) {
          ImGui::LogToBuffer(0);
        }
        (void)dialog.render();
        if (frame == kWarmupFrames - 1 && GImGui && GImGui->LogEnabled) {
          rendered_text.assign(GImGui->LogBuffer.begin(),
                               GImGui->LogBuffer.end());
          ImGui::LogFinish();
        }
        if (ImGuiWindow *win = PropertiesUiTestSupport::findWindowContaining(
                "###ImportMonstersDialog")) {
          modal_rect = win->Rect();
        }
      });
  require(dialog.isOpen() &&
              dialog.getOptions().import_mode ==
                  UI::ImportMonstersDialog::ImportMode::Spawns &&
              dialog.getOptions().merge_mode ==
                  UI::ImportMonstersDialog::MergeMode::ReplaceAll,
          "Scenario #15: ImportMonstersDialog must stay open in ReplaceAll spawns mode");
  require(rendered_text.find("Replace All Spawns") != std::string::npos &&
              rendered_text.find("All existing spawns and creatures") !=
                  std::string::npos &&
              rendered_text.find("Replace & Import") != std::string::npos,
          "Scenario #15: ImportMonstersDialog must render Replace All warning FeedbackBanner and destructive Replace & Import CTA");
  require(modal_rect.GetWidth() > 420.0f &&
              modal_rect.Max.x <= static_cast<float>(kShotWidth) + 1.0f &&
              modal_rect.Max.y <= static_cast<float>(kShotHeight) + 1.0f,
          "Scenario #15: ImportMonstersDialog must fit cleanly inside viewport");
  env.save("15_import_monsters_replace_warn.png", rgba);
}

void captureScenario23DirtyDialogCloseGuard(CaptureEnv &env) {
  env.imgui.applyTheme(ThemeType::DocumentDark, 1.0f);

  AppLogic::MapTabManager tabs;
  tabs.openMap(makeVisualMockMap("forgotten_realms"),
               Utils::toUtf8Path("forgotten_realms.otbm"));
  auto *session = tabs.getSession(0);
  require(session != nullptr && session->getMap() != nullptr,
          "Scenario #23: Mock session creation failed");

  FeedbackService feedback;
  Presentation::StatusBar status_bar;
  UI::MapPropertiesDialog dlg;
  Presentation::MapPropertiesController ctrl;
  UI::FeedbackModalHost host;
  ctrl.setFeedbackSink(&feedback);
  require(ctrl.open({
              .dialog = &dlg,
              .map = session->getMap(),
              .session_id = session->getID(),
              .document = session,
              .history = session,
              .feedback = &feedback,
          }),
          "Scenario #23: MapPropertiesController::open failed");

  Presentation::StatusBarResult bar_res{};
  ImRect bar_rect{};
  ImRect dock_rect{};
  ImRect dlg_rect{};
  ImRect modal_rect{};
  std::vector<uint8_t> last_rgba;

  auto step = [&]() {
    env.imgui.beginFrame(env.gpu.device, env.gpu.staging, env.frame_ctx,
                         env.target);
    Presentation::StatusBarContext bar_ctx{};
    bar_ctx.feedback = &feedback;
    bar_ctx.baseline_text = "Ready | Client 15.25 (Canary)";
    renderMockEditorShell(bar_ctx, status_bar, bar_res, bar_rect, dock_rect);

    ctrl.processFrame({
        .dialog = &dlg,
        .document = session,
        .history = session,
        .active_session_id = session->getID(),
        .show_notifications = false,
        .feedback = &feedback,
    });
    host.render(feedback, nullptr);

    if (ImGuiWindow *w =
            PropertiesUiTestSupport::findWindowContaining("###MapPropertiesDialog")) {
      dlg_rect = w->Rect();
    }
    if (ImGuiWindow *popup = ImGui::GetTopMostAndVisiblePopupModal()) {
      modal_rect = popup->Rect();
    }
    last_rgba = env.imgui.endAndReadTopDown(env.gpu.device, env.gpu.staging,
                                            env.frame_ctx, env.target);
  };

  step();
  ImGuiWindow *right_w =
      PropertiesUiTestSupport::findWindowByLeaf("##MapPropsRight");
  require(right_w != nullptr, "Scenario #23: ##MapPropsRight must exist");
  PropertiesUiTestSupport::setInputTextValue(
      right_w, right_w->GetID("##desc"),
      "Forgotten Realms - Unsaved description edit", step);
  require(dlg.hasPendingChanges() &&
              std::string_view(dlg.windowTitle()) ==
                  "Map Properties*###MapPropertiesDialog",
          "Scenario #23: Dirty MapPropertiesDialog must render 'Map Properties*'");

  ImGuiWindow *dlg_win =
      PropertiesUiTestSupport::findWindowContaining("###MapPropertiesDialog");
  require(dlg_win != nullptr, "Scenario #23: MapPropertiesDialog must exist");
  ImGui::FocusWindow(dlg_win);
  PropertiesUiTestSupport::pressKey(step, ImGuiKey_Escape);
  for (int i = 0; i < kWarmupFrames; ++i) {
    step();
  }

  const auto front = feedback.frontModal();
  require(dlg.isOpen() && host.isModalOpen() && front != nullptr &&
              front->options.size() == 3u &&
              front->options[0].label == "Apply" &&
              front->options[1].label == "Discard" &&
              front->options[2].label == "Cancel",
          "Scenario #23: Dirty guard modal must display [Apply] [Discard] [Cancel] over Map Properties*");
  require(dlg_rect.GetWidth() >= 680.0f && modal_rect.GetWidth() >= 340.0f &&
              modal_rect.Max.x <= static_cast<float>(kShotWidth) + 1.0f &&
              modal_rect.Max.y <= static_cast<float>(kShotHeight) + 1.0f,
          "Scenario #23: Dialog and guard modal must fit cleanly inside viewport");
  env.save("23_dirty_dialog_close_guard.png", last_rgba);
  feedback.cancelAllPendingModals();
  step();
}

} // namespace

void runImportScenarios(CaptureEnv &env) {
  captureScenario13ImportMapOverwriteBanner(env);
  captureScenario14ImportMapOobChoice(env);
  captureScenario15ImportMonstersReplaceWarn(env);
  captureScenario23DirtyDialogCloseGuard(env);
}

} // namespace SystemFeedbackVisual
