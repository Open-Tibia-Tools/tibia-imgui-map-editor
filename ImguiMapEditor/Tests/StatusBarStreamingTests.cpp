#include "Presentation/StatusBar.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Sprites/SpriteAsyncLoader.h"
#include "Rendering/Sprites/SpriteLoadQueue.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/Feedback/FeedbackService.h"
#include "Tests/MockSpriteSource.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"

#include <SDL3/SDL.h>
#include <chrono>
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

using namespace MapEditor;
using namespace std::chrono_literals;
using PropertiesUiTestSupport::activateItem;
using PropertiesUiTestSupport::clickScreenPos;
using PropertiesUiTestSupport::findWindowContaining;
using PropertiesUiTestSupport::require;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;

void testStatusBarStreamingDebounceAndPills() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ImGui::GetIO().ConfigFlags |=
      ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
  ApplyTheme(ThemeType::DocumentDark);

  Services::UserFeedback::FeedbackService feedback;
  Presentation::StatusBar status_bar;

  Presentation::StatusBarResult res{};
  auto renderBar = [&](Presentation::StatusBarContext ctx) {
    ctx.feedback = &feedback;
    ctx.baseline_text = "Ready | Client 15.25";
    runImGuiFrame([&]() { res = status_bar.render(ctx); });
  };

  const auto t0 = std::chrono::steady_clock::time_point{10'000ms};

  // 1. pending <= 32 under 250ms stays hidden.
  renderBar({.pending_sprite_loads = 1u, .now = t0});
  require(!status_bar.isSpriteStreamingPillVisible() &&
              !res.sprite_streaming_pill_shown,
          "pending=1 at t=0 must remain hidden");
  renderBar({.pending_sprite_loads = 32u, .now = t0 + 249ms});
  require(!status_bar.isSpriteStreamingPillVisible() &&
              !res.sprite_streaming_pill_shown,
          "pending=32 at t=249ms must remain hidden (threshold is > 32 or >= 250ms)");

  // 2. pending > 32 shows immediately (even on frame 0 after reset).
  status_bar.reset();
  renderBar({.pending_sprite_loads = 33u, .now = t0 + 500ms});
  require(status_bar.isSpriteStreamingPillVisible() &&
              res.sprite_streaming_pill_shown,
          "pending=33 (> 32) must show streaming pill immediately");

  // Staying non-zero keeps the pill visible without flicker while draining.
  renderBar({.pending_sprite_loads = 12u, .now = t0 + 516ms});
  require(status_bar.isSpriteStreamingPillVisible() &&
              res.sprite_streaming_pill_shown,
          "Pill must stay visible while pending drains from 33 to 12");

  // 3. pending == 5 for >= 250ms shows.
  status_bar.reset();
  const auto t1 = t0 + 1'000ms;
  renderBar({.pending_sprite_loads = 5u, .now = t1});
  require(!status_bar.isSpriteStreamingPillVisible() &&
              !res.sprite_streaming_pill_shown,
          "pending=5 at t1 must stay hidden");
  renderBar({.pending_sprite_loads = 5u, .now = t1 + 249ms});
  require(!status_bar.isSpriteStreamingPillVisible() &&
              !res.sprite_streaming_pill_shown,
          "pending=5 at t1+249ms must stay hidden");
  renderBar({.pending_sprite_loads = 5u, .now = t1 + 250ms});
  require(status_bar.isSpriteStreamingPillVisible() &&
              res.sprite_streaming_pill_shown,
          "pending=5 for >= 250ms must show streaming pill");

  // 4. Dropping to 0 hides pill and resets debounce timer.
  renderBar({.pending_sprite_loads = 0u, .now = t1 + 260ms});
  require(!status_bar.isSpriteStreamingPillVisible() &&
              !res.sprite_streaming_pill_shown,
          "Dropping pending to 0 must hide streaming pill");

  const auto t2 = t1 + 300ms;
  renderBar({.pending_sprite_loads = 5u, .now = t2});
  require(!status_bar.isSpriteStreamingPillVisible() &&
              !res.sprite_streaming_pill_shown,
          "New pending=5 after drop-to-0 must restart debounce timer");
  renderBar({.pending_sprite_loads = 5u, .now = t2 + 249ms});
  require(!status_bar.isSpriteStreamingPillVisible() &&
              !res.sprite_streaming_pill_shown,
          "Restarted debounce must stay hidden at +249ms");
  renderBar({.pending_sprite_loads = 5u, .now = t2 + 250ms});
  require(status_bar.isSpriteStreamingPillVisible() &&
              res.sprite_streaming_pill_shown,
          "Restarted debounce must show at +250ms");

  // 5. failed > 0 renders failure pill and clicking it requests log drawer.
  renderBar({.pending_sprite_loads = 0u,
             .failed_sprite_loads = 0u,
             .now = t2 + 300ms});
  require(!res.failed_sprites_pill_shown,
          "Zero failed sprites must not show failure pill");

  renderBar({.pending_sprite_loads = 0u,
             .failed_sprite_loads = 1u,
             .now = t2 + 320ms});
  require(res.failed_sprites_pill_shown,
          "failed=1 must render sprite failure pill");

  renderBar({.pending_sprite_loads = 0u,
             .failed_sprite_loads = 4u,
             .now = t2 + 340ms});
  require(res.failed_sprites_pill_shown,
          "failed=4 must render sprite failure pill");

  ImGuiWindow *sb_win = findWindowContaining(Presentation::StatusBar::kWindowName);
  require(sb_win != nullptr, "StatusBar sidebar window must exist");

  bool clicked_failed = false;
  bool opened_log = false;
  auto stepClickFailed = [&]() {
    renderBar({.pending_sprite_loads = 0u,
               .failed_sprite_loads = 4u,
               .now = t2 + 360ms});
    clicked_failed |= res.failed_sprites_clicked;
    opened_log |= res.open_log_drawer_requested;
  };
  activateItem(sb_win, sb_win->GetID("###StatusBarSpriteErrors"),
               stepClickFailed);
  require(clicked_failed && opened_log,
          "Clicking sprite failure pill must set failed_sprites_clicked and open_log_drawer_requested");

  // 6. Similarity indexing pill with progress clamping (including NaN).
  renderBar({.visual_indexing_active = false,
             .visual_indexing_progress = 0.5f,
             .now = t2 + 400ms});
  require(!res.visual_indexing_pill_shown,
          "Inactive visual indexing must hide indexing pill");

  for (const float progress :
       {0.0f, 0.42f, 1.0f, -0.5f, 1.5f,
        std::numeric_limits<float>::quiet_NaN()}) {
    renderBar({.visual_indexing_active = true,
               .visual_indexing_progress = progress,
               .now = t2 + 420ms});
    require(res.visual_indexing_pill_shown,
            "Active visual indexing must render suggestions indexing pill");
  }
}

void testStatusBarNarrowPriorityLayoutAndSmallFont() {
  // P1-7: Narrow viewport with all 4 pills active must keep clickable
  // Warnings/Log badge and Sprite Error pill strictly inside viewport bounds.
  {
    ScopedHeadlessImGui imgui(ImVec2(320.0f, 600.0f));
    ImGui::GetIO().ConfigFlags |=
        ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
    ApplyTheme(ThemeType::DocumentLight);

    Services::UserFeedback::FeedbackService feedback;
    feedback.postWarnings({.title = "Narrow Test",
                           .warnings = {"W1", "W2"},
                           .source = "MapLoad",
                           .respect_suppress_preference = false});
    Presentation::StatusBar status_bar;
    Presentation::StatusBarResult res{};
    const auto now = std::chrono::steady_clock::time_point{20'000ms};
    auto stepNarrow = [&]() {
      runImGuiFrame([&]() {
        res = status_bar.render({
            .feedback = &feedback,
            .baseline_text = "Very long status message that clips on narrow windows",
            .pending_sprite_loads = 150u,
            .failed_sprite_loads = 3u,
            .visual_indexing_active = true,
            .visual_indexing_progress = 0.75f,
            .now = now,
        });
      });
    };
    stepNarrow();
    stepNarrow();

    ImGuiWindow *sb_win = findWindowContaining(Presentation::StatusBar::kWindowName);
    require(sb_win != nullptr, "Narrow StatusBar window must exist");
    require(res.failed_sprites_pill_shown && !res.visual_indexing_pill_shown,
            "Narrow StatusBar must keep clickable sprite error pill and drop lower-priority indexing pill (P1-7)");

    // Geometrically click the right-anchored Warnings/Log badge inside the 320px viewport
    bool opened_log = false;
    auto stepClickBadge = [&]() {
      stepNarrow();
      opened_log |= res.open_log_drawer_requested;
    };
    clickScreenPos(stepClickBadge, 320.0f - 28.0f,
                   sb_win->Pos.y + sb_win->Size.y * 0.5f);
    require(opened_log,
            "Warnings/Log badge must stay inside 320px viewport and remain clickable (P1-7)");
  }

  // P2: 12pt MIN_BASE_SIZE must not overflow bar_h with pill_h
  {
    ScopedHeadlessImGui imgui(ImVec2(800.0f, 400.0f));
    UI::Typography::setBaseSize(UI::Typography::MIN_BASE_SIZE);
    ApplyTheme(ThemeType::WhiteIsWhite);
    Services::UserFeedback::FeedbackService feedback;
    Presentation::StatusBar status_bar;
    Presentation::StatusBarResult res{};
    runImGuiFrame([&]() {
      res = status_bar.render({.feedback = &feedback,
                               .baseline_text = "Ready",
                               .failed_sprite_loads = 1u});
    });
    require(res.rendered_height >= ImGui::GetFrameHeight() &&
                res.failed_sprites_pill_shown,
            "StatusBar at 12pt MIN_BASE_SIZE must fit pills cleanly inside bar_h");
    UI::Typography::setBaseSize(UI::Typography::DEFAULT_BASE_SIZE);
  }
}

void testSpriteManagerAndAsyncLoaderTelemetryCounts() {
  Services::SpriteAsyncLoader loader;
  require(loader.getPendingCount() == 0u && loader.getFailedCount() == 0u,
          "Fresh SpriteAsyncLoader must report 0 pending and 0 failed");

  auto src = std::make_shared<TestSupport::MockSpriteSource>();
  src->addSolidRange(1u, 10u);
  Services::SpriteManager manager(src);

  require(manager.getPendingLoadCount() == 0u &&
              manager.getFailedLoadCount() == 0u,
          "SpriteManager before initializeAsync must report 0 pending and 0 failed");

  require(manager.initializeAsync(1u),
          "SpriteManager::initializeAsync must succeed headlessly");
  manager.requestSpritesAsync({1u, 2u, 3u, 0u, 2u});
  require(manager.getPendingLoadCount() == 3u &&
              manager.getFailedLoadCount() == 0u,
          "SpriteManager must report deduplicated pending sprite count");

  manager.clearCache();
  require(manager.getPendingLoadCount() == 0u &&
              manager.getFailedLoadCount() == 0u,
          "clearCache() must reset pending and failed telemetry counts");
}

void testSpriteAsyncLoaderProcessDrainingAndFailureTracking() {
  // 1) Always-on headless SpriteLoadQueue worker decode check: valid, missing
  //    (nullopt), and exception-throwing sprite IDs drain with exact success flags.
  {
    Services::SpriteLoadQueue queue(1u);
    queue.setLoader([](uint32_t id) -> std::optional<IO::DecodedSprite> {
      if (id == 1u || id == 2u) {
        IO::DecodedSprite s;
        s.width = 32u;
        s.height = 32u;
        s.rgba_data.assign(32u * 32u * 4u, 255u);
        return s;
      }
      if (id == 9002u) {
        throw std::runtime_error("simulated corrupt sprite decode");
      }
      return std::nullopt;
    });

    const std::vector<uint32_t> batch{1u, 2u, 9001u, 9002u};
    queue.requestSprites(batch);

    std::unordered_map<uint32_t, bool> outcomes;
    std::vector<Services::SpriteLoadQueue::LoadResult> drained;
    for (int i = 0; i < 2000 && outcomes.size() < batch.size(); ++i) {
      queue.drainCompletedSprites(drained);
      for (const auto &r : drained) {
        outcomes[r.sprite_id] = r.success;
      }
      if (outcomes.size() < batch.size()) {
        std::this_thread::sleep_for(1ms);
      }
    }
    require(outcomes.size() == 4u && outcomes[1u] && outcomes[2u] &&
                !outcomes[9001u] && !outcomes[9002u],
            "SpriteLoadQueue must decode valid sprites and mark missing/throwing sprites failed");
  }

  // 2) Full SpriteAsyncLoader::process() & SpriteManager::processAsyncLoads()
  //    draining + failure count tracking when an SDL_GPU adapter is available.
  struct OptionalGpuSession {
    bool video_init = false;
    Rendering::GpuDevice device;
    OptionalGpuSession() {
      video_init = SDL_InitSubSystem(SDL_INIT_VIDEO);
      if (video_init) {
        (void)device.initialize(Rendering::GpuDevice::Options{.debug_mode = false});
      }
    }
    ~OptionalGpuSession() {
      device.shutdown();
      if (video_init) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
      }
    }
  };

  OptionalGpuSession gpu;
  if (!gpu.device.isValid()) {
    std::cout << "[INFO] Skipping GPU-backed SpriteAsyncLoader::process() check "
                 "(no SDL_GPU adapter available in this environment)\n";
    return;
  }

  // 2a) Direct SpriteAsyncLoader::process(): valid sprites upload & drain
  //     pending to 0; missing (nullopt) and truncated RGBA buffers increment failed.
  {
    Rendering::AtlasManager atlas;
    Services::SpriteAsyncLoader loader;
    loader.setGpuDevice(&gpu.device);
    require(loader.initialize(
                1u,
                [](uint32_t id) -> std::optional<IO::DecodedSprite> {
                  if (id >= 1u && id <= 3u) {
                    IO::DecodedSprite s;
                    s.width = 32u;
                    s.height = 32u;
                    s.rgba_data.assign(32u * 32u * 4u, 200u);
                    return s;
                  }
                  if (id == 9002u) {
                    // Truncated buffer (< 32*32*4 bytes) must fail in process()
                    IO::DecodedSprite bad;
                    bad.width = 32u;
                    bad.height = 32u;
                    bad.rgba_data.assign(16u, 255u);
                    return bad;
                  }
                  return std::nullopt;
                }),
            "SpriteAsyncLoader::initialize failed");

    loader.request({1u, 2u, 3u, 9001u, 9002u});
    require(loader.getPendingCount() == 5u && loader.getFailedCount() == 0u,
            "SpriteAsyncLoader must queue 5 pending sprites before process()");

    size_t total_uploaded = 0u;
    for (int i = 0; i < 2000 && loader.getPendingCount() > 0u; ++i) {
      total_uploaded += loader.process(atlas, nullptr);
      if (loader.getPendingCount() > 0u) {
        std::this_thread::sleep_for(1ms);
      }
    }
    require(loader.getPendingCount() == 0u,
            "SpriteAsyncLoader::process() must drain pending count to 0");
    require(total_uploaded == 3u,
            "SpriteAsyncLoader::process() must upload all 3 valid sprites");
    require(loader.getFailedCount() == 2u && loader.isFailed(9001u) &&
                loader.isFailed(9002u) && !loader.isFailed(1u),
            "SpriteAsyncLoader::process() must increment failed count for missing & truncated sprites");

    // Re-requesting already-failed sprites must be ignored (no infinite retry).
    loader.request({9001u, 9002u});
    require(loader.getPendingCount() == 0u && loader.getFailedCount() == 2u,
            "Already-failed sprite IDs must not re-enter pending queue");

    loader.clear();
    require(loader.getPendingCount() == 0u && loader.getFailedCount() == 0u,
            "SpriteAsyncLoader::clear() must reset failed & pending counts");
    atlas.shutdown();
  }

  // 2b) End-to-end SpriteManager::processAsyncLoads() -> StatusBar failure pill.
  {
    auto src = std::make_shared<TestSupport::MockSpriteSource>();
    src->addSolidRange(1u, 3u);
    Services::SpriteManager manager(src);
    manager.setGpuDevice(&gpu.device);
    require(manager.initializeAsync(1u),
            "GPU-backed SpriteManager::initializeAsync failed");

    manager.requestSpritesAsync({1u, 2u, 9999u});
    require(manager.getPendingLoadCount() == 3u,
            "SpriteManager must queue 3 sprites (2 valid + 1 missing)");

    size_t uploaded = 0u;
    for (int i = 0; i < 2000 && manager.getPendingLoadCount() > 0u; ++i) {
      uploaded += manager.processAsyncLoads();
      if (manager.getPendingLoadCount() > 0u) {
        std::this_thread::sleep_for(1ms);
      }
    }
    require(manager.getPendingLoadCount() == 0u && uploaded == 2u &&
                manager.getFailedLoadCount() == 1u && manager.isFailed(9999u) &&
                manager.getLoadedRegion(1u) != nullptr &&
                manager.getLoadedRegion(2u) != nullptr,
            "SpriteManager::processAsyncLoads() must drain pending, upload valid sprites, and count failures");

    ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
    ApplyTheme(ThemeType::DocumentDark);
    Services::UserFeedback::FeedbackService feedback;
    Presentation::StatusBar status_bar;
    Presentation::StatusBarResult bar_res{};
    runImGuiFrame([&]() {
      bar_res = status_bar.render({
          .feedback = &feedback,
          .baseline_text = "Ready",
          .pending_sprite_loads = manager.getPendingLoadCount(),
          .failed_sprite_loads = manager.getFailedLoadCount(),
      });
    });
    require(!bar_res.sprite_streaming_pill_shown &&
                bar_res.failed_sprites_pill_shown,
            "StatusBar must display failed-sprites pill from drained SpriteManager telemetry");

    manager.clearCache();
    require(manager.getPendingLoadCount() == 0u &&
                manager.getFailedLoadCount() == 0u,
            "SpriteManager::clearCache() must clear drained counts");
    manager.shutdownGpu();
  }
}

} // namespace

int main() {
  try {
    testStatusBarStreamingDebounceAndPills();
    testStatusBarNarrowPriorityLayoutAndSmallFont();
    testSpriteManagerAndAsyncLoaderTelemetryCounts();
    testSpriteAsyncLoaderProcessDrainingAndFailureTracking();
    std::cout << "StatusBarStreamingTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "StatusBarStreamingTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
