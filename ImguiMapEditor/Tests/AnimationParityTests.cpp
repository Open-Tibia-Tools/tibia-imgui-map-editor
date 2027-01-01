#include "Core/Config.h"
#include "Core/UiAnimationMode.h"
#include "IO/Loader/SourceFragments.h"
#include "Rendering/Animation/CreatureAnimation.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Tile/ChunkAnimationPatcher.h"
#include "Services/AppSettings.h"
#include "Services/ConfigService.h"
#include "Services/ViewSettings.h"
#include "Tests/TestEntry.h"

#include <array>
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

void testSentinelStartFrameParity() {
  using Rendering::ItemAnimation;

  const std::vector<std::pair<uint32_t, uint32_t>> durs = {
      {100, 100}, {200, 200}, {300, 300}};
  const std::vector<std::pair<uint32_t, uint32_t>> eq4 = {
      {100, 100}, {100, 100}, {100, 100}, {100, 100}};
  const std::vector<std::pair<uint32_t, uint32_t>> eq5 = {
      {100, 100}, {100, 100}, {100, 100}, {100, 100}, {100, 100}};
  const std::array<std::pair<int, int>, 5> coords = {{
      {0, 0}, {5, 7}, {100, 200}, {-13, 42}, {512, 1024}}};

  // 1. Legacy (!use_explicit) with sentinel start_frame 255/254 resolves to phase 0
  //    in lockstep across tiles regardless of animation_mode.
  for (const uint8_t sentinel : {uint8_t{255}, uint8_t{254}}) {
    for (const uint8_t mode : {uint8_t{0}, uint8_t{1}}) {
      require(ItemAnimation::getPhaseFromAnimation(4, false, mode, 0, sentinel, {}, 0, 0, 5, 7, 7) == 0,
              "Legacy sentinel start_frame must start at phase 0");
      require(ItemAnimation::getPhaseFromAnimation(4, false, mode, 0, sentinel, {}, 0, 500, 19, 31, 6) == 1,
              "Legacy sentinel start_frame must advance in lockstep across tiles");
    }
  }

  // 2. A1-2: sync mode (animation_mode == 1) with start_frame sentinels 255/254
  //    must resolve to start_phase = 0 and remain strictly identical across tiles.
  for (const uint8_t sentinel : {uint8_t{255}, uint8_t{254}}) {
    for (const auto &[tx, ty] : coords) {
      require(ItemAnimation::getPhaseFromAnimation(3, true, 1, 0, sentinel, durs, 600, 0, tx, ty, 7) == 0,
              "Sync mode sentinel start_frame must start at phase 0 across all tiles");
      require(ItemAnimation::getPhaseFromAnimation(3, true, 1, 0, sentinel, durs, 600, 150, tx, ty, 7) == 1,
              "Sync mode sentinel start_frame must stay in lockstep at t=150");
      require(ItemAnimation::getPhaseFromAnimation(3, true, 1, 0, sentinel, durs, 600, 350, tx, ty, 7) == 2,
              "Sync mode sentinel start_frame must stay in lockstep at t=350");
      require(ItemAnimation::getPhaseFromAnimation(3, true, 1, 0, sentinel, durs, 600, 600, tx, ty, 7) == 0,
              "Sync mode sentinel start_frame must wrap in lockstep at t=600");
    }
  }

  // Concrete Tibia 10.98 sea/shoreline wave border lockstep:
  // frames=14, mode=1 (SYNC), loop=0, start_frame=255 (and 254), 14x(200,200), total=2800ms.
  const std::vector<std::pair<uint32_t, uint32_t>> sea_durs(14, {200, 200});
  for (const uint8_t sentinel : {uint8_t{255}, uint8_t{254}}) {
    for (int64_t t = 0; t <= 5600; t += 50) {
      const int expected = static_cast<int>((t % 2800) / 200);
      for (int tx = 50; tx <= 57; ++tx) {
        for (int ty = 100; ty <= 107; ++ty) {
          for (const int tz : {6, 7}) {
            const int phase = ItemAnimation::getPhaseFromAnimation(
                14, true, 1, 0, sentinel, sea_durs, 2800, t, tx, ty, tz);
            require(phase == expected,
                    "10.98 sea/shoreline sync animation must stay in exact lockstep across tiles");
          }
        }
      }
    }
  }

  // Explicit start_frame in 1..253 preserves start_frame % frames in sync lockstep.
  for (const auto &[tx, ty] : coords) {
    require(ItemAnimation::getPhaseFromAnimation(4, true, 1, 0, 2, eq4, 400, 0, tx, ty, 7) == 2,
            "Sync explicit start_frame=2 must start at phase 2 across all tiles");
    require(ItemAnimation::getPhaseFromAnimation(4, true, 1, 0, 253, eq4, 400, 0, tx, ty, 7) == 1,
            "Sync explicit start_frame=253 must start at 253 % 4 == 1 across all tiles");
  }

  // 3. Async mode (animation_mode == 0) with start_frame sentinels 255/254
  //    must decorrelate deterministically per tile and advance sequentially.
  for (const uint8_t sentinel : {uint8_t{255}, uint8_t{254}}) {
    const int p0 = ItemAnimation::getPhaseFromAnimation(4, true, 0, 0, sentinel, eq4, 400, 0, 5, 7, 7);
    const int p0_repeat = ItemAnimation::getPhaseFromAnimation(4, true, 0, 0, sentinel, eq4, 400, 0, 5, 7, 7);
    require(p0 >= 0 && p0 < 4 && p0 == p0_repeat,
            "Async sentinel must produce deterministic in-range phase for same tile");

    for (int step = 1; step <= 4; ++step) {
      const int p_step = ItemAnimation::getPhaseFromAnimation(
          4, true, 0, 0, sentinel, eq4, 400, step * 100, 5, 7, 7);
      require(p_step == (p0 + step) % 4,
              "Async sentinel must advance sequentially through all phases");
    }

    // Verify spatial decorrelation for both 400ms and 500ms (kLegacyStepMs multiple) cycles.
    bool saw_distinct_4 = false;
    bool saw_distinct_5 = false;
    const int base_5 = ItemAnimation::getPhaseFromAnimation(5, true, 0, 0, sentinel, eq5, 500, 0, 0, 0, 7);
    require(base_5 >= 0 && base_5 < 5, "Async 5-frame sentinel must stay in range");
    require(ItemAnimation::getPhaseFromAnimation(5, true, 0, 0, sentinel, eq5, 500, 100, 0, 0, 7) ==
                (base_5 + 1) % 5,
            "Async 5-frame sentinel must advance sequentially");

    for (int tx = 0; tx < 16; ++tx) {
      const int p4 = ItemAnimation::getPhaseFromAnimation(
          4, true, 0, 0, sentinel, eq4, 400, 0, tx, tx * 3, 7);
      const int p5 = ItemAnimation::getPhaseFromAnimation(
          5, true, 0, 0, sentinel, eq5, 500, 0, tx, tx * 3, 7);
      require(p4 >= 0 && p4 < 4 && p5 >= 0 && p5 < 5,
              "Async sentinel start_frame 254/255 must never produce out-of-range phases");
      if (p4 != p0) saw_distinct_4 = true;
      if (p5 != base_5) saw_distinct_5 = true;
    }
    require(saw_distinct_4 && saw_distinct_5,
            "Async sentinel start_frame 254/255 must decorrelate across tile positions");
  }

  // Non-uniform durations in async sentinel mode: exact per-phase dwell time & smooth wrap.
  std::array<int, 3> dwell{0, 0, 0};
  const int p_start = ItemAnimation::getPhaseFromAnimation(3, true, 0, 0, 255, durs, 600, 0, 11, 23, 7);
  int prev = p_start;
  int transitions = 0;
  for (int64_t t = 0; t < 600; ++t) {
    const int p = ItemAnimation::getPhaseFromAnimation(3, true, 0, 0, 255, durs, 600, t, 11, 23, 7);
    require(p >= 0 && p < 3, "Async non-uniform sentinel phase out of range");
    ++dwell[static_cast<size_t>(p)];
    if (p != prev) {
      require(p == (prev + 1) % 3, "Async non-uniform sentinel must advance forward sequentially");
      prev = p;
      ++transitions;
    }
  }
  require(dwell[0] == 100 && dwell[1] == 200 && dwell[2] == 300,
          "Async non-uniform sentinel must preserve exact per-phase durations");
  require(transitions == 2 || transitions == 3,
          "Async non-uniform sentinel must transition cleanly over one full cycle");
  require(ItemAnimation::getPhaseFromAnimation(3, true, 0, 0, 255, durs, 600, 600, 11, 23, 7) == p_start,
          "Async non-uniform sentinel must wrap cleanly after total_duration");

  std::cout << "[PASS] ItemAnimation sentinel sync/async parity cases\n";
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

  // 3. A1-3: forward loop starts from explicit start_frame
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

void testItemAnimationIsAsyncAndCompileDedup() {
  using Rendering::ItemAnimation;

  Domain::ItemType legacy;
  legacy.frames = 4;
  legacy.has_animation_data = false;
  legacy.animation_mode = 0;
  require(!ItemAnimation::isAsync(legacy),
          "Legacy DAT item must not be async even with animation_mode==0");

  Domain::ItemType sync_item;
  sync_item.frames = 4;
  sync_item.has_animation_data = true;
  sync_item.animation_mode = 1;
  sync_item.frame_durations = {{200, 200}, {200, 200}, {200, 200}, {200, 200}};
  sync_item.total_duration = 800;
  sync_item.pattern_x = 4;
  sync_item.pattern_y = 4;
  sync_item.sprite_ids.resize(64, 100);
  require(!ItemAnimation::isAsync(sync_item),
          "Explicit sync item must report isAsync() == false");

  Domain::ItemType async_item;
  async_item.frames = 3;
  async_item.has_animation_data = true;
  async_item.animation_mode = 0;
  async_item.frame_durations = {{150, 150}, {150, 150}, {150, 150}};
  async_item.total_duration = 450;
  async_item.sprite_ids = {200, 201, 202};
  require(ItemAnimation::isAsync(async_item),
          "Explicit async item with durations and mode==0 must report isAsync() == true");

  Domain::ItemType single_frame_async = async_item;
  single_frame_async.frames = 1;
  require(!ItemAnimation::isAsync(single_frame_async),
          "1-frame item must report isAsync() == false");

  Domain::ItemType empty_dur_async = async_item;
  empty_dur_async.frame_durations.clear();
  require(!ItemAnimation::isAsync(empty_dur_async),
          "Async item with empty durations must report isAsync() == false");

  // 32x32 (1,024-tile) 4x4 patterned water chunk + 2 async torches
  std::vector<Rendering::AnimatedPatch> raw;
  raw.reserve(1026);
  for (int ty = 0; ty < 32; ++ty) {
    for (int tx = 0; tx < 32; ++tx) {
      Rendering::AnimatedPatch p;
      p.local_instance_index = static_cast<uint32_t>(ty * 32 + tx);
      p.item_type = &sync_item;
      p.tile_x = tx;
      p.tile_y = ty;
      p.tile_z = 7;
      p.pattern_layer_base =
          static_cast<uint16_t>((ty % 4) * 4 + (tx % 4));
      p.current_sprite_id = static_cast<uint32_t>(100 + p.pattern_layer_base);
      p.anchor_x = static_cast<float>(tx * 32);
      p.anchor_y = static_cast<float>(ty * 32);
      p.single_cell_1x1 = true;
      raw.push_back(p);
    }
  }
  for (int k = 0; k < 2; ++k) {
    Rendering::AnimatedPatch p;
    p.local_instance_index = static_cast<uint32_t>(1024 + k);
    p.item_type = &async_item;
    p.tile_x = k + 1;
    p.tile_y = k + 2;
    p.tile_z = 7;
    p.current_sprite_id = 200;
    p.anchor_x = static_cast<float>((k + 1) * 32);
    p.anchor_y = static_cast<float>((k + 2) * 32);
    p.single_cell_1x1 = true;
    raw.push_back(p);
  }

  Rendering::CompiledAnimatedPatches compiled;
  Rendering::compileAnimatedPatches(raw, 250, false, compiled);
  require(compiled.sync_groups.size() == 1u,
          "Expected 1 SyncAnimatedItemGroup for 32x32 water chunk");
  require(compiled.sync_groups[0].slot_count == 16u,
          "Expected 16 variant slots for 4x4 patterned water chunk");
  require(compiled.sync_groups[0].last_phase ==
              ItemAnimation::getPhase(sync_item, 250, 0, 0, 0),
          "Expected group.last_phase to match baked_global_ms");
  require(compiled.sync_slots.size() == 16u,
          "Expected 16 total sync_slots");
  require(compiled.sync_instances.size() == 1024u,
          "Expected 1024 sync_instances");
  for (const auto &slot : compiled.sync_slots) {
    require(slot.instance_count == 64u && slot.single_cell_1x1,
            "Expected each 4x4 water variant slot to own 64 instances");
  }
  require(compiled.async_patches.size() == 2u,
          "Expected 2 async torch patches to remain in async_patches");

  Rendering::compileAnimatedPatches(raw, 250, true, compiled);
  require(compiled.sync_groups.size() == 1u &&
              compiled.sync_groups[0].last_phase == -1,
          "has_pending_sprites must initialize group.last_phase to -1");

  std::cout << "[PASS] ItemAnimation::isAsync and compileAnimatedPatches dedup\n";
}

} // namespace

TME_TEST_MAIN(AnimationParityTests) {
  try {
    testLegacyAndAsyncSyncItemAnimation();
    testSentinelStartFrameParity();
    testCreatureAnimationRules();
    testSettingsTomlRoundTrip();
    testItemAnimationIsAsyncAndCompileDedup();
    std::cout << "ALL AnimationParityTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TEST FAILED: " << e.what() << "\n";
    return 1;
  }
}
