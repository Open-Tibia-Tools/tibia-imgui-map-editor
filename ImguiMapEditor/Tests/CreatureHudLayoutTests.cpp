#include "Core/Config.h"
#include "Core/CreatureHudLayout.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/CreatureType.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "IO/Loader/SourceFragments.h"
#include "IO/SpawnXmlReader.h"
#include "Presentation/Overlays/CreatureHudOverlay.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/ViewSettings.h"
#include "UI/Core/Typography.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <glm/glm.hpp>
#include <imgui.h>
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
  requireNear(kDefaultTextHeight, 12.0f, "kDefaultTextHeight");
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
  requireNear(at_1x.name_bottom_y, 188.0f, "1x name_bottom_y");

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
  requireNear(at_2x.name_bottom_y, 178.0f, "2x name_bottom_y constant 2px gap");

  // 50% zoom: anchor shifts by 0.5x tile offset; bar & spacing stay constant px
  const NameBarLayout at_half =
      computeCreatureNameBarLayout(100.0f, 200.0f, 0.5f, 8, 8);
  requireNear(at_half.anchor_x, 104.0f, "0.5x anchor_x");
  requireNear(at_half.bar_background.y, 195.0f, "0.5x bar_y");
  requireNear(at_half.bar_background.w, 31.0f, "0.5x bar_w constant");
  requireNear(at_half.health_fill.w, 29.0f, "0.5x fill_w constant");
  requireNear(at_half.name_bottom_y, 193.0f, "0.5x name_bottom_y");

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
  requireNear(elevated.name_bottom_y, 176.0f, "elevated name_bottom_y");
}

void testNameBarSpacingPushGuard() {
  // Tight glyph height <= 10px (12 - 2) leaves bar_y untouched
  const NameBarLayout fit =
      computeCreatureNameBarLayout(100.0f, 200.0f, 1.0f, 8, 8, 0.0f, 0.0f, 10.0f);
  requireNear(fit.bar_background.y, 190.0f, "10px glyph does not push bar");
  requireNear(fit.name_bottom_y, 188.0f, "10px glyph keeps 2px gap");

  // Tall glyph height 14px pushes bar down by 4px to preserve 2px separation
  const NameBarLayout pushed =
      computeCreatureNameBarLayout(100.0f, 200.0f, 1.0f, 8, 8, 0.0f, 0.0f, 14.0f);
  requireNear(pushed.bar_background.y, 194.0f, "14px glyph pushes bar_y down");
  requireNear(pushed.health_fill.y, 195.0f, "14px glyph moves fill_y with bar");
  requireNear(pushed.name_bottom_y, 192.0f, "14px glyph preserves 2px gap");

  // Negative measured height is ignored safely
  const NameBarLayout neg =
      computeCreatureNameBarLayout(100.0f, 200.0f, 1.0f, 8, 8, 0.0f, 0.0f, -5.0f);
  requireNear(neg.bar_background.y, 190.0f, "negative glyph height ignored");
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
  require(shouldRenderCreatureHud(true, true, true, false, 1.0f),
          "all enabled at 100%");
  require(shouldRenderCreatureHud(true, true, false, false, 0.15f),
          "names only at 15% (below 20% OVERLAY_ZOOM_THRESHOLD)");
  require(shouldRenderCreatureHud(true, false, true, false, 0.10f),
          "timers only at exact 10% boundary");
  require(!shouldRenderCreatureHud(true, true, true, false, 0.099f),
          "hidden below 10% zoom");
  require(!shouldRenderCreatureHud(false, true, true, false, 1.0f),
          "master show_creatures=false hides both");
  require(!shouldRenderCreatureHud(true, false, false, false, 1.0f),
          "both sub-toggles false skips render");
  require(!shouldRenderCreatureHud(true, true, true, true, 1.0f),
          "minimap mode suppresses creature HUD");
}

void testDisplacementAndAmendmentA4Fallback() {
  Services::ClientDataService client_data;

  IO::ClientItem citizen128{};
  citizen128.id = Domain::kDefaultUnknownCreatureOutfit.lookType;
  citizen128.category = IO::DatCategory::Outfit;
  citizen128.has_offset = true;
  citizen128.offset_x = 8;
  citizen128.offset_y = 8;
  client_data.registerOutfitData(citizen128);

  IO::ClientItem cat_outfit{};
  cat_outfit.id = 276;
  cat_outfit.category = IO::DatCategory::Outfit;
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

  // 2. lookMount takes precedence over lookType
  Domain::Outfit mounted{};
  mounted.lookType = 276;
  mounted.lookMount = 368;
  require(CreatureHudOverlay::resolveSpriteDisplacement(mounted,
                                                        &client_data) ==
              CreatureHudOverlay::SpriteDisplacement{12, 14},
          "lookMount offset overrides lookType offset");

  // 3. Existing mount with has_offset=false returns {0, 0} without fallback
  Domain::Outfit mounted_zero{};
  mounted_zero.lookType = 276;
  mounted_zero.lookMount = 369;
  require(CreatureHudOverlay::resolveSpriteDisplacement(mounted_zero,
                                                        &client_data) ==
              CreatureHudOverlay::SpriteDisplacement{0, 0},
          "registered mount without offset returns {0, 0}");

  // 4. Missing mount falls through to lookType
  Domain::Outfit missing_mount{};
  missing_mount.lookType = 276;
  missing_mount.lookMount = 9999;
  require(CreatureHudOverlay::resolveSpriteDisplacement(missing_mount,
                                                        &client_data) ==
              CreatureHudOverlay::SpriteDisplacement{6, 10},
          "missing mount falls back to lookType");

  // 5. Standard lookType returns its own offset
  Domain::Outfit cat{};
  cat.lookType = 276;
  require(CreatureHudOverlay::resolveSpriteDisplacement(cat, &client_data) ==
              CreatureHudOverlay::SpriteDisplacement{6, 10},
          "standard lookType returns its offset");

  // 6. Amendment A4: lookItem == 0 && lookType == 0 falls back to outfit 128
  Domain::Outfit empty_outfit{};
  require(CreatureHudOverlay::resolveSpriteDisplacement(empty_outfit,
                                                        &client_data) ==
              CreatureHudOverlay::SpriteDisplacement{8, 8},
          "A4: zero lookType falls back to outfit 128 displacement");

  // 7. Amendment A4: unknown/unregistered lookType falls back to outfit 128
  Domain::Outfit missing_looktype{};
  missing_looktype.lookType = 4040;
  require(CreatureHudOverlay::resolveSpriteDisplacement(missing_looktype,
                                                        &client_data) ==
              CreatureHudOverlay::SpriteDisplacement{8, 8},
          "A4: missing lookType falls back to outfit 128 displacement");

  // 8. Null client_data returns {0, 0} safely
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

  const NameBarLayout hidpi =
      computeCreatureNameBarLayout(100.0f, 200.0f, 1.0f, 8, 8, 0.0f, 0.0f, 0.0f, 2.0f);
  requireNear(hidpi.bar_background.w, 62.0f, "2x DPI bar_w");
  requireNear(hidpi.bar_background.h, 8.0f, "2x DPI bar_h");
  requireNear(hidpi.health_fill.x, hidpi.bar_background.x + 2.0f, "2x DPI fill inset x");
  requireNear(hidpi.health_fill.y, hidpi.bar_background.y + 2.0f, "2x DPI fill inset y");
  requireNear(hidpi.health_fill.w, 58.0f, "2x DPI fill_w");
  requireNear(hidpi.health_fill.h, 4.0f, "2x DPI fill_h");
  requireNear(hidpi.name_bottom_y, hidpi.bar_background.y - 4.0f, "2x DPI name_bottom_y");

  const TimerLayout timer_hidpi = computeCreatureTimerLayout(100.0f, 200.0f, 1.0f, 2.0f);
  requireNear(timer_hidpi.right_x, 128.0f, "2x DPI timer right_x");
  requireNear(timer_hidpi.bottom_y, 228.0f, "2x DPI timer bottom_y");

  requireNear(computeNameTextTopY(190.0f, 13.0f, 11.0f, 1.0f), 176.0f, "1x name text_y");
  requireNear(computeNameTextTopY(190.0f, 26.0f, 22.0f, 2.0f), 162.0f, "2x DPI name text_y");
  requireNear(computeNameTextTopY(190.0f, 13.0f, 0.0f, 1.0f), 175.0f, "zero-ascent name fallback");
  requireNear(computeTimerTextTopY(230.0f, 13.0f, 11.0f, 1.0f), 219.0f, "1x timer text_y");
  requireNear(computeTimerTextTopY(230.0f, 26.0f, 22.0f, 2.0f), 207.0f, "2x DPI timer text_y");
  requireNear(computeTimerTextTopY(230.0f, 13.0f, 0.0f, 1.0f), 217.0f, "zero-ascent timer fallback");
}

struct MockCamera final : public Domain::ICoordinateTransformer {
  glm::vec2 origin_tile{98.0f, 98.0f};
  glm::vec2 viewport_pos{0.0f, 0.0f};
  glm::vec2 viewport_size{800.0f, 600.0f};
  float zoom = 2.0f;
  int floor = 7;

  Domain::Position screenToTile(const glm::vec2 &p) const override {
    const float tp = Config::Rendering::TILE_SIZE * zoom;
    return Domain::Position(static_cast<int32_t>(std::floor(origin_tile.x + (p.x - viewport_pos.x) / tp)),
                            static_cast<int32_t>(std::floor(origin_tile.y + (p.y - viewport_pos.y) / tp)),
                            static_cast<int16_t>(floor));
  }
  glm::vec2 tileToScreen(const Domain::Position &t) const override {
    const float tp = Config::Rendering::TILE_SIZE * zoom;
    return viewport_pos + glm::vec2((static_cast<float>(t.x) - origin_tile.x) * tp,
                                    (static_cast<float>(t.y) - origin_tile.y) * tp);
  }
  glm::vec2 getCameraPosition() const override { return origin_tile; }
  float getZoom() const override { return zoom; }
  int getCurrentFloor() const override { return floor; }
  glm::vec2 getViewportPos() const override { return viewport_pos; }
  glm::vec2 getViewportSize() const override { return viewport_size; }
};

void writeTextFile(const std::filesystem::path &path, std::string_view content) {
  std::ofstream out(path, std::ios::binary);
  require(out.is_open(), "Failed to create temp XML test file");
  out.write(content.data(), static_cast<std::streamsize>(content.size()));
  require(out.good(), "Failed to write temp XML test file");
}

size_t countVertsInRect(const ImDrawList &dl, float x0, float y0, float x1, float y1,
                        ImU32 required_col = 0u) {
  size_t count = 0;
  for (int i = 0; i < dl.VtxBuffer.Size; ++i) {
    const ImDrawVert &v = dl.VtxBuffer[i];
    if (v.pos.x >= x0 && v.pos.x <= x1 && v.pos.y >= y0 && v.pos.y <= y1 &&
        (required_col == 0u || v.col == required_col)) {
      ++count;
    }
  }
  return count;
}

void testEndToEndMonsterTimerAndNameHudRender() {
  Domain::ChunkedMap map;
  const Domain::Position cat_pos{100, 100, 7};
  const Domain::Position lizzie_pos{104, 100, 7};
  require(map.getOrCreateTile(cat_pos) != nullptr, "create Cat tile");
  require(map.getOrCreateTile(lizzie_pos) != nullptr, "create Lizzie tile");

  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  TempFileGuard monster_xml{std::filesystem::temp_directory_path() /
                            std::format("tme_hud_monsters_{}.xml", stamp)};
  TempFileGuard npc_xml{std::filesystem::temp_directory_path() /
                        std::format("tme_hud_npcs_{}.xml", stamp)};
  writeTextFile(monster_xml.path,
                "<?xml version=\"1.0\"?>\n<monsters>\n"
                "  <monster centerx=\"100\" centery=\"100\" centerz=\"7\" radius=\"2\">\n"
                "    <monster name=\"Cat\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"90\" direction=\"2\" />\n"
                "  </monster>\n</monsters>\n");
  writeTextFile(npc_xml.path,
                "<?xml version=\"1.0\"?>\n<npcs>\n"
                "  <npc centerx=\"104\" centery=\"100\" centerz=\"7\" radius=\"1\">\n"
                "    <npc name=\"Lizzie\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\" direction=\"2\" />\n"
                "  </npc>\n</npcs>\n");

  const auto m_res = IO::SpawnXmlReader::read(monster_xml.path, map, IO::SpawnKindFilter::MonstersOnly);
  const auto n_res = IO::SpawnXmlReader::read(npc_xml.path, map, IO::SpawnKindFilter::NpcsOnly);
  require(m_res.success && m_res.creatures_loaded == 1, "SpawnXmlReader loaded Cat monster");
  require(n_res.success && n_res.creatures_loaded == 1, "SpawnXmlReader loaded Lizzie NPC");
  const Domain::Creature *cat = map.getTile(cat_pos)->getCreature();
  const Domain::Creature *lizzie = map.getTile(lizzie_pos)->getCreature();
  require(cat && !cat->is_npc && cat->spawn_time == 90, "Cat is monster with 90s spawn_time");
  require(lizzie && lizzie->is_npc && lizzie->spawn_time == 60, "Lizzie is NPC with 60s spawn_time");

  struct ImGuiGuard {
    ImGuiContext *ctx = nullptr;
    ~ImGuiGuard() {
      UI::Typography::setBoldFont(nullptr);
      if (ctx) ImGui::DestroyContext(ctx);
    }
  } guard{ImGui::CreateContext()};

  ImGuiIO &io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.DisplaySize = ImVec2(800.0f, 600.0f);
  io.DeltaTime = 1.0f / 60.0f;
  ImFont *regular_font = io.Fonts->AddFontDefault();
  ImFont *bold_font = io.Fonts->AddFontDefault();
  io.FontDefault = regular_font;
  unsigned char *pixels = nullptr;
  int tex_w = 0, tex_h = 0;
  io.Fonts->GetTexDataAsRGBA32(&pixels, &tex_w, &tex_h);

  UI::Typography::setBoldFont(nullptr);
  require(UI::Typography::resolveFont(UI::Typography::Weight::Bold) == regular_font,
          "resolveFont(Bold) falls back to regular font when bold is unset");
  UI::Typography::setBoldFont(bold_font);
  require(UI::Typography::resolveFont(UI::Typography::Weight::Bold) == bold_font,
          "resolveFont(Bold) returns registered bold font");
  require(UI::Typography::resolveFont(UI::Typography::Weight::Regular) == regular_font,
          "resolveFont(Regular) returns regular font");

  ImGui::NewFrame();
  {
    UI::Typography::ScopedFont bold_scope(UI::Typography::Role::Small, UI::Typography::Weight::Bold);
    require(ImGui::GetFont() == bold_font, "ScopedFont(Bold) activates bold font");
    UI::Typography::ScopedFont nested_reg(UI::Typography::Role::Body, UI::Typography::Weight::Regular);
    require(ImGui::GetFont() == regular_font, "Nested ScopedFont(Regular) restores regular font");
  }

  MockCamera camera;
  CreatureHudOverlay overlay;
  ImDrawList dl(ImGui::GetDrawListSharedData());
  const ImU32 col_green = IM_COL32(kGreen.r, kGreen.g, kGreen.b, kGreen.a);
  const ImU32 col_black = IM_COL32(kBlack.r, kBlack.g, kBlack.b, kBlack.a);
  const glm::vec2 cat_tl = camera.tileToScreen(cat_pos);
  const glm::vec2 liz_tl = camera.tileToScreen(lizzie_pos);
  const float tile_px = kTileSize * camera.zoom;

  auto runPass = [&](bool show_creatures, bool show_names, bool show_timers) {
    dl._ResetForNewFrame();
    dl.PushTexture(io.Fonts->TexRef);
    dl.PushClipRectFullScreen();
    Services::ViewSettings settings{};
    settings.show_creatures = show_creatures;
    settings.show_creature_names = show_names;
    settings.show_creature_timers = show_timers;
    settings.show_as_minimap = false;
    overlay.render(&dl, camera, &map, nullptr, settings, 7);
  };

  // A: Both ON -> Cat gets name+bar AND bottom-right "90s"; Lizzie gets name+bar only
  runPass(true, true, true);
  require(countVertsInRect(dl, cat_tl.x + tile_px * 0.4f, cat_tl.y + tile_px * 0.5f,
                           cat_tl.x + tile_px, cat_tl.y + tile_px, col_green) > 0 &&
              countVertsInRect(dl, cat_tl.x + tile_px * 0.4f, cat_tl.y + tile_px * 0.5f,
                               cat_tl.x + tile_px, cat_tl.y + tile_px, col_black) > 0,
          "Cat monster must render outlined #00BC00 spawn timer in bottom-right corner");
  require(countVertsInRect(dl, liz_tl.x + tile_px * 0.4f, liz_tl.y + tile_px * 0.5f,
                           liz_tl.x + tile_px, liz_tl.y + tile_px) == 0,
          "Lizzie NPC must NOT render a spawn timer in bottom-right corner");
  require(countVertsInRect(dl, liz_tl.x - 20.0f, liz_tl.y - 40.0f,
                           liz_tl.x + tile_px + 20.0f, liz_tl.y + 4.0f, col_green) > 0,
          "Lizzie NPC must still render name and health bar");

  // B: Names ON, Timers OFF -> Cat bottom-right corner has zero timer vertices
  runPass(true, true, false);
  require(countVertsInRect(dl, cat_tl.x + tile_px * 0.4f, cat_tl.y + tile_px * 0.5f,
                           cat_tl.x + tile_px, cat_tl.y + tile_px) == 0,
          "show_creature_timers=false must suppress Cat spawn timer");
  require(dl.VtxBuffer.Size > 0, "show_creature_names=true still emits names and bars");

  // C: Names OFF, Timers ON -> Only Cat bottom-right timer renders; no bars/names above tiles
  runPass(true, false, true);
  require(countVertsInRect(dl, cat_tl.x + tile_px * 0.4f, cat_tl.y + tile_px * 0.5f,
                           cat_tl.x + tile_px, cat_tl.y + tile_px, col_green) > 0,
          "Timers-only mode must still render Cat spawn timer");
  require(countVertsInRect(dl, cat_tl.x - 20.0f, cat_tl.y - 40.0f,
                           cat_tl.x + tile_px + 20.0f, cat_tl.y + 4.0f) == 0,
          "show_creature_names=false must suppress names and bars");

  // D: Master show_creatures OFF -> Zero vertices emitted
  runPass(false, true, true);
  require(dl.VtxBuffer.Size == 0, "show_creatures=false must suppress all creature HUD");

  ImGui::Render();
}

} // namespace

int main() {
  try {
    testConstantsAndPalette();
    testNameBarLayoutAnchorAndZoom();
    testNameBarSpacingPushGuard();
    testTimerLayoutVisibilityAndFormatting();
    testRenderGatingThresholds();
    testDisplacementAndAmendmentA4Fallback();
    testDisplayOutfitNpcAndElevationHelpers();
    testViewSettingsPersistenceAndPreviewDefaults();
    testBaselineTypographyAndHiDpiLayout();
    testEndToEndMonsterTimerAndNameHudRender();
    std::cout << "CreatureHudLayoutTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "CreatureHudLayoutTests FAILED: " << e.what() << '\n';
    return 1;
  }
}
