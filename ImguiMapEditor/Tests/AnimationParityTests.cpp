#include "Core/Config.h"
#include "Core/UiAnimationMode.h"
#include "IO/Loader/SourceFragments.h"
#include "Rendering/Animation/CreatureAnimation.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Services/AppSettings.h"
#include "Services/ConfigService.h"
#include "Services/ViewSettings.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace MapEditor;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void testLegacyAndAsyncSyncItemAnimation() {
  using Rendering::ItemAnimation;

  // 1. Pre-10.50 legacy sync animation: has_animation_data=false, empty durations, 500ms/frame
  require(ItemAnimation::getPhaseFromAnimation(4, false, 1, 0, 0, {}, 0, 0) == 0,
          "Legacy frame at t=0 should be 0");
  require(ItemAnimation::getPhaseFromAnimation(4, false, 1, 0, 0, {}, 0, 499) == 0,
          "Legacy frame at t=499 should be 0");
  require(ItemAnimation::getPhaseFromAnimation(4, false, 1, 0, 0, {}, 0, 500) == 1,
          "Legacy frame at t=500 should be 1");
  require(ItemAnimation::getPhaseFromAnimation(4, false, 1, 0, 0, {}, 0, 1500) == 3,
          "Legacy frame at t=1500 should be 3");
  require(ItemAnimation::getPhaseFromAnimation(4, false, 1, 0, 0, {}, 0, 2000) == 0,
          "Legacy frame at t=2000 should wrap to 0");

  // 2. 10.50+ async mode with per-frame durations
  const std::vector<std::pair<uint32_t, uint32_t>> durs = {
      {100, 100}, {200, 200}, {300, 300}};
  require(ItemAnimation::getPhaseFromAnimation(3, true, 0, 0, 0, durs, 600, 0) == 0,
          "Async t=0 should be 0");
  require(ItemAnimation::getPhaseFromAnimation(3, true, 0, 0, 0, durs, 600, 150) == 1,
          "Async t=150 should be 1");
  require(ItemAnimation::getPhaseFromAnimation(3, true, 0, 0, 0, durs, 600, 350) == 2,
          "Async t=350 should be 2");
  require(ItemAnimation::getPhaseFromAnimation(3, true, 0, 0, 0, durs, 600, 600) == 0,
          "Async t=600 should wrap to 0");

  // 3. P1-30: start_frame == 255 (random) and 254 (sync/max) sentinels resolve
  //    deterministically via tile-position hash even in sync mode (animation_mode=1)
  {
    const int p255_a =
        ItemAnimation::getPhaseFromAnimation(4, true, 1, 0, 255,
                                             {{100, 100}, {100, 100}, {100, 100}, {100, 100}},
                                             400, 0, 5, 7, 7);
    const int p255_repeat =
        ItemAnimation::getPhaseFromAnimation(4, true, 1, 0, 255,
                                             {{100, 100}, {100, 100}, {100, 100}, {100, 100}},
                                             400, 0, 5, 7, 7);
    require(p255_a >= 0 && p255_a < 4 && p255_a == p255_repeat,
            "start_frame=255 must produce deterministic in-range phase for same tile");

    const int p255_next =
        ItemAnimation::getPhaseFromAnimation(4, true, 1, 0, 255,
                                             {{100, 100}, {100, 100}, {100, 100}, {100, 100}},
                                             400, 100, 5, 7, 7);
    require(p255_next == (p255_a + 1) % 4,
            "start_frame=255 must advance sequentially from its deterministic start phase");

    bool saw_distinct_255 = false;
    bool saw_distinct_254 = false;
    const int base_254 =
        ItemAnimation::getPhaseFromAnimation(4, true, 1, 0, 254,
                                             {{100, 100}, {100, 100}, {100, 100}, {100, 100}},
                                             400, 0, 0, 0, 7);
    require(base_254 >= 0 && base_254 < 4, "start_frame=254 must stay in range");
    for (int tx = 0; tx < 16; ++tx) {
      const int p55 = ItemAnimation::getPhaseFromAnimation(
          4, true, 1, 0, 255,
          {{100, 100}, {100, 100}, {100, 100}, {100, 100}}, 400, 0, tx, tx * 3, 7);
      const int p54 = ItemAnimation::getPhaseFromAnimation(
          4, true, 1, 0, 254,
          {{100, 100}, {100, 100}, {100, 100}, {100, 100}}, 400, 0, tx, tx * 3, 7);
      require(p55 >= 0 && p55 < 4 && p54 >= 0 && p54 < 4,
              "Sentinel start_frame 254/255 must never produce out-of-range phases");
      if (p55 != p255_a) saw_distinct_255 = true;
      if (p54 != base_254) saw_distinct_254 = true;
    }
    require(saw_distinct_255 && saw_distinct_254,
            "P1-30: start_frame 255 and 254 must decorrelate across tile positions");
  }

  // 4. A1-3: forward loop starts from explicit start_frame
  const int p_start_1 =
      ItemAnimation::getPhaseFromAnimation(3, true, 0, 0, 1, durs, 600, 0, 0, 0, 0);
  require(p_start_1 == 1, "Explicit start_frame=1 should begin at phase 1");
  const int p_start_1_next =
      ItemAnimation::getPhaseFromAnimation(3, true, 0, 0, 1, durs, 600, 200, 0, 0, 0);
  require(p_start_1_next == 2, "Explicit start_frame=1 after 200ms should advance to phase 2");

  // 5. A1-4: loop_count > 0 holds terminal frame (frames - 1) after loops finish
  const int p_hold =
      ItemAnimation::getPhaseFromAnimation(3, true, 1, 1, 0, durs, 600, 5000);
  require(p_hold == 2, "Finite loop_count=1 must hold at terminal frame 2");

  // 6. A1-5: total_duration == 0 falls back to 500ms per frame instead of freezing
  const int p_zero_tot =
      ItemAnimation::getPhaseFromAnimation(3, true, 1, 0, 0, {}, 0, 500);
  require(p_zero_tot == 1, "total_duration=0 must fall back to 500ms/frame");

  // 7. A1-6: ping-pong (loop_count < 0) works past 32 frames without MAX_PHASES cap
  std::vector<std::pair<uint32_t, uint32_t>> big_durs(40, {10, 10});
  const int p_pp_fwd =
      ItemAnimation::getPhaseFromAnimation(40, true, 1, -1, 0, big_durs, 400, 380);
  require(p_pp_fwd == 38, "Ping-pong with 40 frames at t=380 should hit frame 38");
  const int p_pp_rev =
      ItemAnimation::getPhaseFromAnimation(40, true, 1, -1, 0, big_durs, 400, 410);
  require(p_pp_rev == 37, "Ping-pong with 40 frames should bounce cleanly back to 37");

  // 8. A1-7: euclidean modulo handles negative coordinates safely
  require(ItemAnimation::euclideanModulo(-1, 4) == 3, "euclid(-1,4)==3");
  require(ItemAnimation::euclideanModulo(-5, 4) == 3, "euclid(-5,4)==3");
  require(ItemAnimation::getPhaseFromAnimation(3, true, 0, 0, 0, durs, 600, -100, -3, -7, 7) >= 0,
          "Negative timestamp/coords must never yield negative phase");

  std::cout << "[PASS] ItemAnimation parity cases\n";
}

void testCreatureAnimationRules() {
  namespace CreatureAnimation = Rendering::CreatureAnimation;

  // 1. Paused always returns idle frame 0
  IO::DatItemFragment paused_cfg;
  paused_cfg.has_frame_groups = true;
  paused_cfg.idle_frames = 3;
  paused_cfg.walk_frames = 4;
  paused_cfg.walk_sprite_ids = {1, 2, 3, 4};
  auto res = CreatureAnimation::resolveStandingFrame(paused_cfg, false, 500);
  require(!res.use_walking_group && res.frame == 0 && res.frame_count == 3,
          "Paused outfit must stay on idle frame 0");

  // 2. 10.57+/Protobuf with idle_frames > 1 uses idle group
  paused_cfg.has_animation_data = true;
  paused_cfg.animation_mode = 1;
  paused_cfg.frame_durations = {{100, 100}, {100, 100}, {100, 100}};
  paused_cfg.total_duration = 300;
  res = CreatureAnimation::resolveStandingFrame(paused_cfg, true, 150);
  require(!res.use_walking_group && res.frame == 1 && res.frame_count == 3,
          "Outfit with idle_frames>1 must animate using idle group");

  // 3. 10.57+/Protobuf with idle_frames == 1 && walk_frames > 1 falls back to walking group
  IO::DatItemFragment walk_fallback;
  walk_fallback.has_frame_groups = true;
  walk_fallback.idle_frames = 1;
  walk_fallback.walk_frames = 4;
  walk_fallback.walk_sprite_ids = {10, 11, 12, 13};
  res = CreatureAnimation::resolveStandingFrame(walk_fallback, true, 80);
  require(res.use_walking_group && res.frame == 1 && res.frame_count == 4,
          "Outfit with idle=1 and walk=4 must step walking group at 80ms");

  // 4. Pre-10.57 walk step timing: <=2 frames uses 205ms
  IO::DatItemFragment walk2;
  walk2.has_frame_groups = true;
  walk2.idle_frames = 1;
  walk2.walk_frames = 2;
  walk2.walk_sprite_ids = {10, 11};
  res = CreatureAnimation::resolveStandingFrame(walk2, true, 205);
  require(res.use_walking_group && res.frame == 1 && res.frame_count == 2,
          "Outfit with walk_frames=2 must step at 205ms");

  // 5. Pre-10.57 animate_always uses (1000 / frames)
  IO::DatItemFragment always_cfg;
  always_cfg.has_frame_groups = false;
  always_cfg.animate_always = true;
  always_cfg.frames = 4; // 250ms per frame
  res = CreatureAnimation::resolveStandingFrame(always_cfg, true, 250);
  require(!res.use_walking_group && res.frame == 1,
          "animate_always 4-frame outfit must step at 250ms");

  // 6. Classic 3-frame outfit skips standing frame 0 (alternates 1, 2 at 205ms)
  IO::DatItemFragment classic3;
  classic3.has_frame_groups = false;
  classic3.animate_always = false;
  classic3.frames = 3;
  auto c0 = CreatureAnimation::resolveStandingFrame(classic3, true, 0);
  auto c1 = CreatureAnimation::resolveStandingFrame(classic3, true, 205);
  auto c2 = CreatureAnimation::resolveStandingFrame(classic3, true, 410);
  require(!c0.use_walking_group && c0.frame == 1 && c1.frame == 2 && c2.frame == 1,
          "Classic 3-frame outfit must alternate frames 1 and 2 at 205ms");

  std::cout << "[PASS] CreatureAnimation rules\n";
}

void testSettingsTomlRoundTrip() {
  const auto tmp_dir = std::filesystem::temp_directory_path() /
                       ("tme_anim_cfg_" +
                        std::to_string(std::chrono::steady_clock::now()
                                           .time_since_epoch()
                                           .count()));
  std::filesystem::create_directories(tmp_dir);
  const auto cfg_path = tmp_dir / "config.toml";

  {
    Services::ConfigService cfg;
    cfg.setConfigPath(cfg_path);

    Services::AppSettings app;
    app.uiAnimationMode = UiAnimationMode::Always;
    app.saveToConfig(cfg);

    Services::ViewSettings view;
    view.animate_items = false;
    view.animate_creatures = true;
    view.saveToConfig(cfg);

    require(cfg.save(), "ConfigService::save failed");
  }

  {
    Services::ConfigService cfg;
    cfg.setConfigPath(cfg_path);
    require(cfg.load(), "ConfigService::load failed");

    Services::AppSettings app;
    app.loadFromConfig(cfg);
    require(app.uiAnimationMode == UiAnimationMode::Always,
            "AppSettings::uiAnimationMode did not round-trip Always");

    Services::ViewSettings view;
    view.loadFromConfig(cfg);
    require(!view.animate_items && view.animate_creatures,
            "ViewSettings animate_items/animate_creatures did not round-trip");
  }

  {
    Services::ConfigService cfg;
    cfg.setConfigPath(cfg_path);
    Services::AppSettings app;
    app.uiAnimationMode = UiAnimationMode::Off;
    app.saveToConfig(cfg);
    Services::ViewSettings view;
    view.animate_items = true;
    view.animate_creatures = false;
    view.saveToConfig(cfg);
    require(cfg.save(), "ConfigService::save (second) failed");

    Services::ConfigService cfg2;
    cfg2.setConfigPath(cfg_path);
    require(cfg2.load(), "ConfigService::load (second) failed");
    Services::AppSettings app2;
    app2.loadFromConfig(cfg2);
    Services::ViewSettings view2;
    view2.loadFromConfig(cfg2);
    require(app2.uiAnimationMode == UiAnimationMode::Off,
            "AppSettings::uiAnimationMode did not round-trip Off");
    require(view2.animate_items && !view2.animate_creatures,
            "ViewSettings second round-trip mismatch");
  }

  std::filesystem::remove_all(tmp_dir);
  std::cout << "[PASS] Settings TOML round-trips\n";
}

} // namespace

int main() {
  try {
    testLegacyAndAsyncSyncItemAnimation();
    testCreatureAnimationRules();
    testSettingsTomlRoundTrip();
    std::cout << "ALL AnimationParityTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TEST FAILED: " << e.what() << "\n";
    return 1;
  }
}
