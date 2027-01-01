#include "Core/Config.h"
#include "Core/CreatureHudLayout.h"
#include "Domain/Creature.h"
#include "Domain/CreatureType.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "IO/Loader/SourceFragments.h"
#include "Presentation/Overlays/CreatureHudOverlay.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/ViewSettings.h"
#include "Tests/CreatureHudRenderTests.h"
#include "Tests/IngamePreviewHudTests.h"
#include "Tests/TestEntry.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace {

using namespace MapEditor;
using namespace MapEditor::Core::CreatureHud;
using MapEditor::Presentation::CreatureHudOverlay;

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

void requireNear(float actual, float expected, std::string_view label) {
  if (std::fabs(actual - expected) > 1e-4f) {
    throw std::runtime_error(
        std::format("{}: expected {}, got {}", label, expected, actual));
  }
}

struct TempFileGuard {
  std::filesystem::path path;
  ~TempFileGuard() {
    if (!path.empty()) {
      std::error_code ec;
      std::filesystem::remove(path, ec);
    }
  }
};

void testConstantsAndPalette() {
  require(kGreen == ColorRgba{0x00, 0xBC, 0x00, 0xFF},
          "kGreen must be exact OTClient #00BC00");
  require(kBlack == ColorRgba{0x00, 0x00, 0x00, 0xFF},
          "kBlack must be exact #000000");
  requireNear(kTileSize, 32.0f, "kTileSize");
  requireNear(kMinZoom, 0.10f, "kMinZoom");
  requireNear(kBarWidth, 31.0f, "kBarWidth");
  requireNear(kBarHeight, 4.0f, "kBarHeight");
  requireNear(kHealthInset, 1.0f, "kHealthInset");
  requireNear(kHealthWidth, 29.0f, "kHealthWidth");
  requireNear(kHealthHeight, 2.0f, "kHealthHeight");
  requireNear(kMinNameBarSpacing, 2.0f, "kMinNameBarSpacing");
  requireNear(kTimerPadding, 2.0f, "kTimerPadding");
  require(Domain::kDefaultUnknownCreatureOutfit.lookType == 128u,
          "Domain::kDefaultUnknownCreatureOutfit.lookType must be 128");

  constexpr std::array<std::array<float, 2>, 8> kExpectedOffsets{{
      {{-1.0f, -1.0f}},
      {{0.0f, -1.0f}},
      {{1.0f, -1.0f}},
      {{-1.0f, 0.0f}},
      {{1.0f, 0.0f}},
      {{-1.0f, 1.0f}},
      {{0.0f, 1.0f}},
      {{1.0f, 1.0f}},
  }};
  require(kOutlineOffsets == kExpectedOffsets,
          "kOutlineOffsets must match 8-direction 1px outline");
}

void testNameBarLayoutAnchorAndZoom() {
  // 100% zoom with typical humanoid/animal sprite displacement (8, 8)
  const NameBarLayout at_1x =
      computeCreatureNameBarLayout(100.0f, 200.0f, 1.0f, 8, 8);
  requireNear(at_1x.anchor_x, 108.0f, "1x anchor_x");
  requireNear(at_1x.bar_background.x, 93.0f, "1x bar_x");
  requireNear(at_1x.bar_background.y, 190.0f, "1x bar_y");
  requireNear(at_1x.bar_background.w, 31.0f, "1x bar_w");
  requireNear(at_1x.bar_background.h, 4.0f, "1x bar_h");
  requireNear(at_1x.health_fill.x, 94.0f, "1x fill_x");
  requireNear(at_1x.health_fill.y, 191.0f, "1x fill_y");
  requireNear(at_1x.health_fill.w, 29.0f, "1x fill_w");
  requireNear(at_1x.health_fill.h, 2.0f, "1x fill_h");

  // 200% zoom: anchor shifts by 2x tile offset; bar & spacing stay constant px
  const NameBarLayout at_2x =
      computeCreatureNameBarLayout(100.0f, 200.0f, 2.0f, 8, 8);
  requireNear(at_2x.anchor_x, 116.0f, "2x anchor_x");
  requireNear(at_2x.bar_background.x, 101.0f, "2x bar_x");
  requireNear(at_2x.bar_background.y, 180.0f, "2x bar_y");
  requireNear(at_2x.bar_background.w, 31.0f, "2x bar_w constant");
  requireNear(at_2x.bar_background.h, 4.0f, "2x bar_h constant");
  requireNear(at_2x.health_fill.w, 29.0f, "2x fill_w constant");
  requireNear(at_2x.health_fill.h, 2.0f, "2x fill_h constant");

  // 50% zoom: anchor shifts by 0.5x tile offset; bar & spacing stay constant px
  const NameBarLayout at_half =
      computeCreatureNameBarLayout(100.0f, 200.0f, 0.5f, 8, 8);
  requireNear(at_half.anchor_x, 104.0f, "0.5x anchor_x");
  requireNear(at_half.bar_background.y, 195.0f, "0.5x bar_y");
  requireNear(at_half.bar_background.w, 31.0f, "0.5x bar_w constant");
  requireNear(at_half.health_fill.w, 29.0f, "0.5x fill_w constant");

  // lookItem creature (displacement 0, 0) centers at tile_x + 16, tile_y - 2
  const NameBarLayout item_disguise =
      computeCreatureNameBarLayout(100.0f, 200.0f, 1.0f, 0, 0);
  requireNear(item_disguise.anchor_x, 116.0f, "lookItem anchor_x");
  requireNear(item_disguise.bar_background.y, 198.0f, "lookItem bar_y");

  // Diagonal elevation (-elev, -elev) shifts anchor up-left with zoom
  const NameBarLayout elevated =
      computeCreatureNameBarLayout(100.0f, 200.0f, 1.0f, 8, 8, 12.0f, 12.0f);
  requireNear(elevated.anchor_x, 96.0f, "elevated anchor_x");
  requireNear(elevated.bar_background.y, 178.0f, "elevated bar_y");
}

void testTimerLayoutVisibilityAndFormatting() {
  const TimerLayout t1 = computeCreatureTimerLayout(100.0f, 200.0f, 1.0f);
  requireNear(t1.right_x, 130.0f, "1x timer right_x");
  requireNear(t1.bottom_y, 230.0f, "1x timer bottom_y");

  const TimerLayout t2 = computeCreatureTimerLayout(100.0f, 200.0f, 2.0f);
  requireNear(t2.right_x, 162.0f, "2x timer right_x");
  requireNear(t2.bottom_y, 262.0f, "2x timer bottom_y");

  const TimerLayout thalf = computeCreatureTimerLayout(100.0f, 200.0f, 0.5f);
  requireNear(thalf.right_x, 114.0f, "0.5x timer right_x");
  requireNear(thalf.bottom_y, 214.0f, "0.5x timer bottom_y");

  // Visibility: monsters with positive spawn_time only; never NPCs
  require(shouldDisplayCreatureTimer(false, 90), "monster 90s visible");
  require(shouldDisplayCreatureTimer(false, 1), "monster 1s visible");
  require(!shouldDisplayCreatureTimer(false, 0), "monster 0s hidden");
  require(!shouldDisplayCreatureTimer(false, -10), "monster negative hidden");
  require(!shouldDisplayCreatureTimer(true, 90), "NPC 90s hidden");
  require(!shouldDisplayCreatureTimer(true, 0), "NPC 0s hidden");

  // Formatting: ASCII "{}s", zero allocations, no minutes conversion
  std::array<char, 16> buf{};
  require(formatSpawnTimerInto(buf, 1) == "1s", "format 1s");
  require(formatSpawnTimerInto(buf, 60) == "60s", "format 60s");
  require(formatSpawnTimerInto(buf, 90) == "90s", "format 90s");
  require(formatSpawnTimerInto(buf, 120) == "120s", "format 120s (not 2m)");
  require(formatSpawnTimerInto(buf, 3600) == "3600s", "format 3600s");
  require(formatSpawnTimerInto(buf, std::numeric_limits<int32_t>::max()) ==
              "2147483647s",
          "format INT32_MAX");
  require(formatSpawnTimerInto(buf, 0).empty(), "format 0 empty");
  require(formatSpawnTimerInto(buf, -5).empty(), "format negative empty");

  std::array<char, 3> tiny{};
  require(formatSpawnTimerInto(tiny, 120).empty(),
          "tiny buffer fails cleanly without truncation/overrun");
  require(formatSpawnTimerInto(tiny, 90) == "90s",
          "exact 3-byte buffer fits 90s");
  std::array<char, 1> too_small{};
  require(formatSpawnTimerInto(too_small, 1).empty(),
          "1-byte buffer returns empty");
}

void testRenderGatingThresholds() {
  // Master toggle + minimap + zoom cutoff (>= 0.10f, independent of 0.20f LOD)
  require(shouldRenderCreatureHud({.show_creatures = true,
                                   .show_creature_names = true,
                                   .show_creature_timers = true,
                                   .show_as_minimap = false},
                                  1.0f),
          "all enabled at 100%");
  require(shouldRenderCreatureHud({.show_creatures = true,
                                   .show_creature_names = true,
                                   .show_creature_timers = false,
                                   .show_as_minimap = false},
                                  0.15f),
          "names only at 15% (below 20% OVERLAY_ZOOM_THRESHOLD)");
  require(shouldRenderCreatureHud({.show_creatures = true,
                                   .show_creature_names = false,
                                   .show_creature_timers = true,
                                   .show_as_minimap = false},
                                  0.10f),
          "timers only at exact 10% boundary");
  require(!shouldRenderCreatureHud({.show_creatures = true,
                                    .show_creature_names = true,
                                    .show_creature_timers = true,
                                    .show_as_minimap = false},
                                   0.099f),
          "hidden below 10% zoom");
  require(!shouldRenderCreatureHud({.show_creatures = false,
                                    .show_creature_names = true,
                                    .show_creature_timers = true,
                                    .show_as_minimap = false},
                                   1.0f),
          "master show_creatures=false hides both");
  require(!shouldRenderCreatureHud({.show_creatures = true,
                                    .show_creature_names = false,
                                    .show_creature_timers = false,
                                    .show_as_minimap = false},
                                   1.0f),
          "both sub-toggles false skips render");
  require(!shouldRenderCreatureHud({.show_creatures = true,
                                    .show_creature_names = true,
                                    .show_creature_timers = true,
                                    .show_as_minimap = true},
                                   1.0f),
          "minimap mode suppresses creature HUD");
}

void testDisplacementAndAmendmentA4Fallback() {
  Services::ClientDataService client_data;

  IO::ClientItem citizen128{};
  citizen128.id = Domain::kDefaultUnknownCreatureOutfit.lookType;
  citizen128.category = IO::DatCategory::Outfit;
  citizen128.pattern_z = 2;
  citizen128.has_offset = true;
  citizen128.offset_x = 8;
  citizen128.offset_y = 8;
  client_data.registerOutfitData(citizen128);

  IO::ClientItem rider_outfit{};
  rider_outfit.id = 129;
  rider_outfit.category = IO::DatCategory::Outfit;
  rider_outfit.pattern_z = 2;
  rider_outfit.has_offset = true;
  rider_outfit.offset_x = 6;
  rider_outfit.offset_y = 10;
  client_data.registerOutfitData(rider_outfit);

  IO::ClientItem cat_outfit{};
  cat_outfit.id = 276;
  cat_outfit.category = IO::DatCategory::Outfit;
  cat_outfit.pattern_z = 1;
  cat_outfit.has_offset = true;
  cat_outfit.offset_x = 6;
  cat_outfit.offset_y = 10;
  client_data.registerOutfitData(cat_outfit);

  IO::ClientItem mount_with_offset{};
  mount_with_offset.id = 368;
  mount_with_offset.category = IO::DatCategory::Outfit;
  mount_with_offset.has_offset = true;
  mount_with_offset.offset_x = 12;
  mount_with_offset.offset_y = 14;
  client_data.registerOutfitData(mount_with_offset);

  IO::ClientItem mount_no_offset{};
  mount_no_offset.id = 369;
  mount_no_offset.category = IO::DatCategory::Outfit;
  mount_no_offset.has_offset = false;
  client_data.registerOutfitData(mount_no_offset);

  // 1. lookItem != 0 always returns {0, 0} (no item drawOffset, no 128 fallback)
  Domain::Outfit item_outfit{};
  item_outfit.lookItem = 2190;
  require(CreatureHudOverlay::resolveSpriteDisplacement(item_outfit,
                                                        &client_data) ==
              CreatureHudOverlay::SpriteDisplacement{0, 0},
          "lookItem creature returns {0, 0}");

  // 2. Mountable outfit (pattern_z > 1): lookMount takes precedence over lookType
  Domain::Outfit mounted{};
  mounted.lookType = 129;
  mounted.lookMount = 368;
  require(CreatureHudOverlay::resolveSpriteDisplacement(mounted,
                                                        &client_data) ==
              CreatureHudOverlay::SpriteDisplacement{12, 14},
          "lookMount offset overrides mountable lookType offset");

  // 3. Non-mountable outfit (pattern_z <= 1) ignores lookMount
  Domain::Outfit non_mountable{};
  non_mountable.lookType = 276;
  non_mountable.lookMount = 368;
  require(CreatureHudOverlay::resolveSpriteDisplacement(non_mountable,
                                                        &client_data) ==
              CreatureHudOverlay::SpriteDisplacement{6, 10},
          "non-mountable outfit (pattern_z <= 1) ignores lookMount");

  // 4. Existing mount with has_offset=false returns {0, 0} without fallback
  Domain::Outfit mounted_zero{};
  mounted_zero.lookType = 129;
  mounted_zero.lookMount = 369;
  require(CreatureHudOverlay::resolveSpriteDisplacement(mounted_zero,
                                                        &client_data) ==
              CreatureHudOverlay::SpriteDisplacement{0, 0},
          "registered mount without offset returns {0, 0}");

  // 5. Missing mount falls through to lookType
  Domain::Outfit missing_mount{};
  missing_mount.lookType = 129;
  missing_mount.lookMount = 9999;
  require(CreatureHudOverlay::resolveSpriteDisplacement(missing_mount,
                                                        &client_data) ==
              CreatureHudOverlay::SpriteDisplacement{6, 10},
          "missing mount falls back to lookType");

  // 6. Standard lookType returns its own offset
  Domain::Outfit cat{};
  cat.lookType = 276;
  require(CreatureHudOverlay::resolveSpriteDisplacement(cat, &client_data) ==
              CreatureHudOverlay::SpriteDisplacement{6, 10},
          "standard lookType returns its offset");

  // 7. Amendment A4: lookItem == 0 && lookType == 0 falls back to outfit 128
  Domain::Outfit empty_outfit{};
  require(CreatureHudOverlay::resolveSpriteDisplacement(empty_outfit,
                                                        &client_data) ==
              CreatureHudOverlay::SpriteDisplacement{8, 8},
          "A4: zero lookType falls back to outfit 128 displacement");

  // 8. Amendment A4: unknown/unregistered lookType falls back to outfit 128
  Domain::Outfit missing_looktype{};
  missing_looktype.lookType = 4040;
  require(CreatureHudOverlay::resolveSpriteDisplacement(missing_looktype,
                                                        &client_data) ==
              CreatureHudOverlay::SpriteDisplacement{8, 8},
          "A4: missing lookType falls back to outfit 128 displacement");

  // 9. Null client_data returns {0, 0} safely
  require(CreatureHudOverlay::resolveSpriteDisplacement(cat, nullptr) ==
              CreatureHudOverlay::SpriteDisplacement{0, 0},
          "null client_data returns {0, 0}");
}

void testDisplayOutfitNpcAndElevationHelpers() {
  Services::ClientDataService client_data;
  if (auto *npc_only = client_data.addMissingCreatureType("Seymour", true)) {
    npc_only->outfit.lookType = 135;
  }
  if (auto *shared_monster =
          client_data.addMissingCreatureType("Guardian", false)) {
    shared_monster->outfit.lookType = 50;
  }
  if (auto *shared_npc = client_data.addMissingCreatureType("Guardian", true)) {
    shared_npc->outfit.lookType = 130;
  }

  // NPC-only catalog lookup even when legacy creature.is_npc was false
  Domain::Creature legacy_seymour("Seymour", 60, 2, false);
  require(CreatureHudOverlay::resolveEffectiveIsNpc(legacy_seymour,
                                                    &client_data),
          "NPC-only catalog entry resolves as NPC");
  require(CreatureHudOverlay::resolveDisplayOutfit(legacy_seymour, &client_data)
                  .lookType == 135,
          "empty creature outfit resolves from NPC catalog via WS1 resolver");

  // Unknown creature with empty outfit falls back to single-source outfit 128
  Domain::Creature unknown_npc("TotallyUnknownNpc", 60, 2, true);
  require(CreatureHudOverlay::resolveDisplayOutfit(unknown_npc, &client_data) ==
              Domain::kDefaultUnknownCreatureOutfit,
          "A4: unknown creature resolves to Domain::kDefaultUnknownCreatureOutfit");
  require(CreatureHudOverlay::resolveDisplayOutfit(unknown_npc, nullptr) ==
              Domain::kDefaultUnknownCreatureOutfit,
          "A4: null client_data empty creature resolves to outfit 128");

  // Out-of-DAT lookType falls back to outfit 128 through ClientDataService
  Services::ClientDataService dat_client;
  IO::ClientItem citizen{};
  citizen.id = Domain::kDefaultUnknownCreatureOutfit.lookType;
  citizen.category = IO::DatCategory::Outfit;
  dat_client.registerOutfitData(citizen);
  Domain::Creature bad_look("BadLookNpc", 60, 2, true);
  bad_look.outfit.lookType = 9999;
  require(CreatureHudOverlay::resolveDisplayOutfit(bad_look, &dat_client) ==
              Domain::kDefaultUnknownCreatureOutfit,
          "A4: out-of-DAT lookType falls back to outfit 128");

  // Same-name monster + NPC disambiguation preserves monster kind
  Domain::Creature monster_guardian("Guardian", 90, 2, false);
  require(!CreatureHudOverlay::resolveEffectiveIsNpc(monster_guardian,
                                                     &client_data),
          "same-name monster stays non-NPC");
  require(CreatureHudOverlay::resolveDisplayOutfit(monster_guardian,
                                                   &client_data)
                  .lookType == 50,
          "monster picks monster catalog outfit");

  Domain::Creature npc_guardian("Guardian", 90, 2, true);
  require(CreatureHudOverlay::resolveEffectiveIsNpc(npc_guardian, &client_data),
          "explicit NPC stays NPC");
  require(CreatureHudOverlay::resolveDisplayOutfit(npc_guardian, &client_data)
                  .lookType == 130,
          "NPC picks NPC catalog outfit");

  // Elevation: ground + non-OnTop items sum and clamp at 24px; OnTop ignored
  Domain::ItemType ground_type{};
  ground_type.group = Domain::ItemGroup::Ground;
  ground_type.flags = Domain::ItemFlag::HasElevation;
  ground_type.elevation = 4;

  Domain::ItemType parcel_type{};
  parcel_type.flags = Domain::ItemFlag::HasElevation;
  parcel_type.elevation = 10;

  Domain::ItemType ontop_type{};
  ontop_type.flags = Domain::ItemFlag::HasElevation | Domain::ItemFlag::OnTop;
  ontop_type.elevation = 12;

  Domain::Tile tile(Domain::Position{100, 100, 7});
  requireNear(CreatureHudOverlay::computeTileElevationPx(tile, nullptr), 0.0f,
              "empty tile elevation");

  tile.emplaceGround(100, &ground_type);
  auto parcel1 = std::make_unique<Domain::Item>(2595);
  parcel1->setType(&parcel_type);
  tile.addStackedItem(std::move(parcel1));

  auto ontop_item = std::make_unique<Domain::Item>(3000);
  ontop_item->setType(&ontop_type);
  tile.addStackedItem(std::move(ontop_item));

  requireNear(CreatureHudOverlay::computeTileElevationPx(tile, nullptr), 14.0f,
              "ground(4) + parcel(10), ignoring OnTop(12)");

  auto parcel2 = std::make_unique<Domain::Item>(2595);
  parcel2->setType(&parcel_type);
  tile.addStackedItem(std::move(parcel2));
  auto parcel3 = std::make_unique<Domain::Item>(2595);
  parcel3->setType(&parcel_type);
  tile.addStackedItem(std::move(parcel3));

  requireNear(CreatureHudOverlay::computeTileElevationPx(tile, nullptr),
              Config::Rendering::MAX_TILE_ELEVATION,
              "stacked elevation clamped to 24px");
}

void testViewSettingsPersistenceAndPreviewDefaults() {
  // Default ViewSettings values match REDUX-WX (both true)
  Services::ViewSettings defaults{};
  require(defaults.show_creature_names,
          "ViewSettings::show_creature_names defaults to true");
  require(defaults.show_creature_timers,
          "ViewSettings::show_creature_timers defaults to true");

  // IngamePreviewRenderer clean preview settings: names ON, timers OFF
  const Services::ViewSettings preview_settings =
      Rendering::IngamePreviewRenderer::makeCleanPreviewSettings();
  require(preview_settings.show_creatures, "preview show_creatures=true");
  require(preview_settings.show_creature_names,
          "preview show_creature_names=true");
  require(!preview_settings.show_creature_timers,
          "preview show_creature_timers=false");

  // ConfigService TOML round-trip in an isolated temp file
  const auto stamp =
      std::chrono::steady_clock::now().time_since_epoch().count();
  TempFileGuard guard{
      std::filesystem::temp_directory_path() /
      std::format("tme_creature_hud_test_{}.toml", stamp)};

  {
    Services::ConfigService writer;
    writer.setConfigPath(guard.path);
    require(writer.load(), "load non-existent temp config succeeds");

    Services::ViewSettings loaded_defaults{};
    loaded_defaults.show_creature_names = false;
    loaded_defaults.show_creature_timers = false;
    loaded_defaults.loadFromConfig(writer);
    require(loaded_defaults.show_creature_names,
            "missing config key defaults show_creature_names to true");
    require(loaded_defaults.show_creature_timers,
            "missing config key defaults show_creature_timers to true");

    Services::ViewSettings modified{};
    modified.show_creature_names = false;
    modified.show_creature_timers = true;
    modified.saveToConfig(writer);
    require(writer.save(), "save temp config succeeds");
  }

  {
    Services::ConfigService reader;
    reader.setConfigPath(guard.path);
    require(reader.load(), "reload saved temp config succeeds");

    Services::ViewSettings reloaded{};
    reloaded.loadFromConfig(reader);
    require(!reloaded.show_creature_names,
            "round-trip persisted show_creature_names=false");
    require(reloaded.show_creature_timers,
            "round-trip persisted show_creature_timers=true");

    reloaded.show_creature_names = true;
    reloaded.show_creature_timers = false;
    reloaded.saveToConfig(reader);
    require(reader.save(), "save second temp config state succeeds");
  }

  {
    Services::ConfigService reader2;
    reader2.setConfigPath(guard.path);
    require(reader2.load(), "reload second temp config succeeds");

    Services::ViewSettings reloaded2{};
    reloaded2.loadFromConfig(reader2);
    require(reloaded2.show_creature_names,
            "round-trip persisted show_creature_names=true");
    require(!reloaded2.show_creature_timers,
            "round-trip persisted show_creature_timers=false");
  }
}

void testBaselineTypographyAndHiDpiLayout() {
  requireNear(kNameBaselineOffsetFromBar, 3.0f, "kNameBaselineOffsetFromBar");
  requireNear(sanitizeUiScale(1.0f), 1.0f, "sanitizeUiScale 1.0");
  requireNear(sanitizeUiScale(0.5f), 1.0f, "sanitizeUiScale < 1");
  requireNear(sanitizeUiScale(-2.0f), 1.0f, "sanitizeUiScale negative");
  requireNear(sanitizeUiScale(std::numeric_limits<float>::quiet_NaN()), 1.0f, "sanitizeUiScale NaN");
  requireNear(sanitizeUiScale(std::numeric_limits<float>::infinity()), 1.0f, "sanitizeUiScale Inf");
  requireNear(sanitizeUiScale(1.5f), 1.5f, "sanitizeUiScale 1.5");
  requireNear(sanitizeUiScale(2.0f), 2.0f, "sanitizeUiScale 2.0");
  requireNear(scaleFontAscent(10.0f, 13.0f, 13.0f), 10.0f, "scaleFontAscent 1:1");
  requireNear(scaleFontAscent(10.0f, 13.0f, 26.0f), 20.0f, "scaleFontAscent 2x bitmap");
  requireNear(scaleFontAscent(0.0f, 13.0f, 26.0f), 0.0f, "scaleFontAscent zero ascent");
  requireNear(scaleFontAscent(10.0f, 0.0f, 26.0f), 0.0f, "scaleFontAscent zero baked size");

  const NameBarLayout hidpi =
      computeCreatureNameBarLayout(100.0f, 200.0f, 1.0f, 8, 8, 0.0f, 0.0f, 2.0f);
  requireNear(hidpi.bar_background.w, 62.0f, "2x DPI bar_w");
  requireNear(hidpi.bar_background.h, 8.0f, "2x DPI bar_h");
  requireNear(hidpi.health_fill.x, hidpi.bar_background.x + 2.0f, "2x DPI fill inset x");
  requireNear(hidpi.health_fill.y, hidpi.bar_background.y + 2.0f, "2x DPI fill inset y");
  requireNear(hidpi.health_fill.w, 58.0f, "2x DPI fill_w");
  requireNear(hidpi.health_fill.h, 4.0f, "2x DPI fill_h");

  const TimerLayout timer_1x = computeCreatureTimerLayout(100.0f, 200.0f, 1.0f, 1.0f);
  const TimerLayout timer_2x = computeCreatureTimerLayout(100.0f, 200.0f, 1.0f, 2.0f);
  requireNear(timer_2x.right_x, 128.0f, "2x DPI timer right_x");
  requireNear(timer_2x.bottom_y, 228.0f, "2x DPI timer bottom_y");

  requireNear(computeNameTextTopY(190.0f, 13.0f, 11.0f, 1.0f), 176.0f, "1x name text_y");
  requireNear(computeNameTextTopY(190.0f, 26.0f, 22.0f, 2.0f), 162.0f, "2x DPI name text_y");
  requireNear(computeNameTextTopY(190.0f, 13.0f, 0.0f, 1.0f), 175.0f, "zero-ascent name fallback");

  // Bottom outline sits consistently (kTimerPadding * ui_scale - outline_px) == 1 * ui_scale inside tile bottom (232)
  const float timer_y_1x = computeTimerTextTopY(timer_1x.bottom_y, 13.0f, 11.0f);
  const float timer_y_2x = computeTimerTextTopY(timer_2x.bottom_y, 26.0f, 22.0f);
  requireNear(timer_y_1x, 219.0f, "1x timer text_y");
  requireNear(232.0f - (timer_y_1x + 11.0f + 1.0f), 1.0f, "1x timer bottom outline 1px inside tile");
  requireNear(timer_y_2x, 206.0f, "2x DPI timer text_y");
  requireNear(232.0f - (timer_y_2x + 22.0f + 2.0f), 2.0f, "2x DPI timer bottom outline 2px inside tile");
  requireNear(computeTimerTextTopY(230.0f, 13.0f, 0.0f), 217.0f, "zero-ascent timer fallback");
}

} // namespace

TME_TEST_MAIN(CreatureHudLayoutTests) {
  try {
    testConstantsAndPalette();
    testNameBarLayoutAnchorAndZoom();
    testTimerLayoutVisibilityAndFormatting();
    testRenderGatingThresholds();
    testDisplacementAndAmendmentA4Fallback();
    testDisplayOutfitNpcAndElevationHelpers();
    testViewSettingsPersistenceAndPreviewDefaults();
    testBaselineTypographyAndHiDpiLayout();
    CreatureHudRenderTests::testEndToEndMonsterTimerAndNameHudRender();
    IngamePreviewHudTests::testMountedPlayerHudDisplacementAndAnchor();
    IngamePreviewHudTests::testIngamePreviewMapCreatureAndPlayerHudRender();
    IngamePreviewHudTests::testRoofCoveredHudDimming();
    std::cout << "CreatureHudLayoutTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "CreatureHudLayoutTests FAILED: " << e.what() << '\n';
    return 1;
  }
}
