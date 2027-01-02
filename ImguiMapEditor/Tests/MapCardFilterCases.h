#pragma once

#include "Core/Tooltips/MapCardChordTracker.h"
#include "Core/Tooltips/MapCardFilterSlot.h"
#include "Core/Tooltips/MapCardLodPolicy.h"
#include "Core/Tooltips/TooltipCardModel.h"
#include "Core/Tooltips/TooltipTextWrap.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/Tooltips/MapCardRegistry.h"
#include "Services/Tooltips/Providers/HouseCardProvider.h"
#include "Services/Tooltips/Providers/TileAttributeCardProvider.h"
#include "Services/Tooltips/Providers/TownTempleCardProvider.h"
#include "Services/ViewSettings.h"

#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace MapCardFilterCases {

using namespace MapEditor;
using namespace MapEditor::Core::Tooltips;
using namespace MapEditor::Domain;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Tooltips;

inline void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

inline void testZoomLodBoundaries() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  require(resolveMapCardZoomTier(-1.0f) == MapCardZoomTier::Hidden,
          "negative zoom must hide cards");
  require(resolveMapCardZoomTier(0.0f) == MapCardZoomTier::Hidden,
          "zero zoom must hide cards");
  require(resolveMapCardZoomTier(nan) == MapCardZoomTier::Hidden,
          "NaN zoom must hide cards");
  require(resolveMapCardZoomTier(inf) == MapCardZoomTier::Hidden,
          "infinity zoom must hide cards");
  require(resolveMapCardZoomTier(0.199f) == MapCardZoomTier::Hidden,
          "0.199f zoom must hide cards");
  require(resolveMapCardZoomTier(0.20f) == MapCardZoomTier::Macro,
          "exact 0.20f must be Macro");
  require(resolveMapCardZoomTier(0.329f) == MapCardZoomTier::Macro,
          "0.329f must stay Macro");
  require(resolveMapCardZoomTier(0.33f) == MapCardZoomTier::Item,
          "exact 0.33f must be Item");
  require(resolveMapCardZoomTier(0.669f) == MapCardZoomTier::Item,
          "0.669f must stay Item");
  require(resolveMapCardZoomTier(0.67f) == MapCardZoomTier::ContainerGrid,
          "exact 0.67f must be ContainerGrid");
  require(resolveMapCardZoomTier(2.0f) == MapCardZoomTier::ContainerGrid,
          "2.0f must be ContainerGrid");

  require(!isMapCardTierVisible(MapCardZoomTier::Hidden, MapCardZoomTier::Macro),
          "Hidden must never show Macro");
  require(isMapCardTierVisible(MapCardZoomTier::Macro, MapCardZoomTier::Macro),
          "Macro must show Macro");
  require(!isMapCardTierVisible(MapCardZoomTier::Macro, MapCardZoomTier::Item),
          "Macro must hide Item");
  require(isMapCardTierVisible(MapCardZoomTier::ContainerGrid, MapCardZoomTier::Item),
          "ContainerGrid must show Item");
}

inline void testTextNormalizationAndUtf8Wrapping() {
  const std::string raw = "Line1\r\nLine2\rLine3\tA\x01\x02" "B\n\n";
  const std::string norm = normalizeReadableText(raw);
  require(norm == "Line1\nLine2\nLine3 AB",
          "normalizeReadableText must convert CRLF/CR, tab->space, strip ctrls, trim trailing LF");

  auto charWidth = [](std::string_view s) {
    size_t cp = 0;
    for (const char ch : s) {
      if ((static_cast<unsigned char>(ch) & 0xC0u) != 0x80u) {
        ++cp;
      }
    }
    return static_cast<float>(cp);
  };

  const std::string utf8 =
      "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9";
  const auto wrapped_u8 = wrapTextLines(utf8, 2.0f, 10u, charWidth);
  require(!wrapped_u8.truncated && wrapped_u8.lines.size() == 3u,
          "5 UTF-8 codepoints wrapped at width 2 must produce 3 lines");
  for (const auto line : wrapped_u8.lines) {
    require(!line.empty() &&
                (static_cast<unsigned char>(line.front()) & 0xC0u) != 0x80u,
            "Wrapped line must never start on a UTF-8 continuation byte");
    require(line.size() % 2u == 0u,
            "2-byte UTF-8 sequence must never be split");
  }

  auto makeLines = [](size_t n) {
    std::string s;
    for (size_t i = 1; i <= n; ++i) {
      if (i > 1) {
        s.push_back('\n');
      }
      s += "L" + std::to_string(i);
    }
    return s;
  };

  const auto w8 = wrapTextLines(makeLines(8), 100.0f, 8u, charWidth);
  require(!w8.truncated && w8.lines.size() == 8u,
          "Exact 8 lines must not truncate");
  const auto w9 = wrapTextLines(makeLines(9), 100.0f, 8u, charWidth);
  require(w9.truncated && w9.lines.size() == 8u,
          "9 lines with maxLines=8 must truncate at 8");

  const auto w12 = wrapTextLines(makeLines(12), 100.0f, 12u, charWidth);
  require(!w12.truncated && w12.lines.size() == 12u,
          "Exact 12 lines must not truncate");
  const auto w13 = wrapTextLines(makeLines(13), 100.0f, 12u, charWidth);
  require(w13.truncated && w13.lines.size() == 12u,
          "13 lines with maxLines=12 must truncate at 12");
}

inline void testFilterStateAndPersistence() {
  MapCardFilterState st;
  require(st.isSlotEnabled(0u), "slot 0 must always be enabled");
  require(!st.isSlotEnabled(100u), "slot >99 must always be disabled");
  for (uint8_t s = kMinMapCardSlot; s <= kMaxMapCardSlot; ++s) {
    require(st.isSlotEnabled(s), "all slots 1..99 must default enabled");
  }

  st.setSlotEnabled(0u, false);
  st.setSlotEnabled(100u, true);
  require(st.isSlotEnabled(0u) && !st.isSlotEnabled(100u),
          "out-of-range setSlotEnabled must be ignored");

  st.setSlotEnabled(3u, false);
  require(!st.isSlotEnabled(3u), "slot 3 must disable");
  require(!st.toggleSlot(42u) && !st.isSlotEnabled(42u), "toggle 42 -> off");
  require(!st.toggleSlot(99u) && !st.isSlotEnabled(99u), "toggle 99 -> off");
  require(st.toggleSlot(42u) && st.isSlotEnabled(42u), "toggle 42 -> on");

  st.setAll(false);
  require(st.isSlotEnabled(0u), "setAll(false) must keep slot 0 enabled");
  require(!st.anyEnabledInRange(1u, 99u), "setAll(false) must clear 1..99");
  st.setSlotEnabled(64u, true);
  require(!st.anyEnabledInRange(1u, 63u) && st.anyEnabledInRange(63u, 64u) &&
              st.anyEnabledInRange(64u, 99u) && !st.anyEnabledInRange(10u, 5u),
          "anyEnabledInRange across lo/hi boundary mismatch");
  st.setAll(true);
  require(st.anyEnabledInRange(1u, 6u) && st.anyEnabledInRange(64u, 99u),
          "setAll(true) must enable 1..99");

  ConfigService cfg;
  cfg.set("view.map_card_disabled_slots",
          std::string(" 3 , 42, 99 , bad , 0 , 100 , 63 , 64 "));
  ViewSettings loaded;
  loaded.loadFromConfig(cfg);
  require(!loaded.map_card_filters.isSlotEnabled(3u) &&
              !loaded.map_card_filters.isSlotEnabled(42u) &&
              !loaded.map_card_filters.isSlotEnabled(63u) &&
              !loaded.map_card_filters.isSlotEnabled(64u) &&
              !loaded.map_card_filters.isSlotEnabled(99u) &&
              loaded.map_card_filters.isSlotEnabled(1u) &&
              loaded.map_card_filters.isSlotEnabled(10u),
          "ViewSettings::loadFromConfig failed to parse disabled slots");

  ConfigService saved_cfg;
  loaded.saveToConfig(saved_cfg);
  require(saved_cfg.get<std::string>("view.map_card_disabled_slots", "") ==
              "3,42,63,64,99",
          "ViewSettings::saveToConfig must serialize canonical sorted CSV");

  ViewSettings roundtrip;
  roundtrip.loadFromConfig(saved_cfg);
  require(roundtrip.map_card_filters == loaded.map_card_filters,
          "ViewSettings filter round-trip mismatch");

  ConfigService empty_cfg;
  empty_cfg.set("view.map_card_disabled_slots", std::string(""));
  ViewSettings all_on;
  all_on.map_card_filters.setAll(false);
  all_on.loadFromConfig(empty_cfg);
  require(all_on.map_card_filters == MapCardFilterState{},
          "Empty disabled_slots string must enable all 1..99");
}

inline void testChordTracker() {
  MapCardChordTracker tracker;

  // Tap Y -> toggle_master
  tracker.onTriggerDown(0.0);
  require(tracker.isTriggerHeld(), "isTriggerHeld must be true when down");
  auto r = tracker.onTriggerUp(0.05);
  require(!tracker.isTriggerHeld() && r.toggle_master && r.toggled_count == 0u,
          "Simple Y tap must toggle master");

  // Y + 0 ignored when no prefix pending
  tracker.onTriggerDown(1.0);
  r = tracker.onDigitPressed(0u, 10u, 1.02);
  require(r.toggled_count == 0u, "Y+0 with no prefix must ignore digit 0");
  r = tracker.onTriggerUp(1.05);
  require(r.toggle_master, "Unconsumed Y+0 must still toggle master on release");

  // Y + 2..9 instant when max_slot == 10
  for (uint8_t d = 2u; d <= 9u; ++d) {
    tracker.onTriggerDown(2.0);
    r = tracker.onDigitPressed(d, 10u, 2.02);
    require(r.toggled_count == 1u && r.toggled_slots[0] == d,
            "Y+2..9 must emit immediately when max_slot==10");
    r = tracker.onTriggerUp(2.05);
    require(!r.toggle_master && r.toggled_count == 0u,
            "Consumed chord release must not toggle master");
  }

  // Y + 1 quick release -> slot 1
  tracker.onTriggerDown(3.0);
  r = tracker.onDigitPressed(1u, 10u, 3.02);
  require(r.toggled_count == 0u && tracker.buildHudState(3.03).pending_prefix == 1u,
          "Y+1 must buffer prefix 1");
  r = tracker.onTriggerUp(3.08);
  require(!r.toggle_master && r.toggled_count == 1u && r.toggled_slots[0] == 1u,
          "Y+1 quick release must emit slot 1");

  // Y + 1 hold >= 280 ms -> slot 1
  tracker.onTriggerDown(4.0);
  (void)tracker.onDigitPressed(1u, 10u, 4.02);
  require(tracker.onTick(4.299).toggled_count == 0u,
          "Before 280ms prefix 1 must remain buffered");
  r = tracker.onTick(4.300);
  require(r.toggled_count == 1u && r.toggled_slots[0] == 1u &&
              tracker.buildHudState(4.300).pending_prefix == 0u,
          "At 280ms prefix 1 must flush");
  require(!tracker.onTriggerUp(4.35).toggle_master,
          "Consumed Y+1 hold release must not toggle master");

  // Y + 1 + 0 -> slot 10
  tracker.onTriggerDown(5.0);
  (void)tracker.onDigitPressed(1u, 10u, 5.02);
  r = tracker.onDigitPressed(0u, 10u, 5.08);
  require(r.toggled_count == 1u && r.toggled_slots[0] == 10u,
          "Y+1+0 must emit slot 10");
  (void)tracker.onTriggerUp(5.10);

  // Y + 1 + 3 when max_slot == 10 -> {1, 3}
  tracker.onTriggerDown(6.0);
  (void)tracker.onDigitPressed(1u, 10u, 6.02);
  r = tracker.onDigitPressed(3u, 10u, 6.08);
  require(r.toggled_count == 2u && r.toggled_slots[0] == 1u &&
              r.toggled_slots[1] == 3u,
          "Y+1+3 with max_slot==10 must emit {1, 3}");
  (void)tracker.onTriggerUp(6.10);

  // Y + 42 and Y + 99 when max_slot == 99
  tracker.onTriggerDown(7.0);
  require(tracker.onDigitPressed(4u, 99u, 7.01).toggled_count == 0u,
          "Y+4 with max_slot==99 must buffer prefix 4");
  r = tracker.onDigitPressed(2u, 99u, 7.05);
  require(r.toggled_count == 1u && r.toggled_slots[0] == 42u,
          "Y+4+2 with max_slot==99 must emit 42");
  (void)tracker.onTriggerUp(7.06);

  tracker.onTriggerDown(8.0);
  require(tracker.onDigitPressed(9u, 99u, 8.01).toggled_count == 0u,
          "Y+9 with max_slot==99 must buffer prefix 9");
  r = tracker.onDigitPressed(9u, 99u, 8.05);
  require(r.toggled_count == 1u && r.toggled_slots[0] == 99u,
          "Y+9+9 with max_slot==99 must emit 99");
  (void)tracker.onTriggerUp(8.06);

  // HUD hold delay (180 ms), hold release does NOT toggle master, cancel, and post-toggle linger (650 ms)
  MapCardChordTracker hud;
  hud.onTriggerDown(0.0);
  require(!hud.buildHudState(0.179).visible,
          "HUD must stay hidden before 180ms hold delay");
  require(hud.buildHudState(0.180).visible,
          "HUD must appear at 180ms hold delay");
  const auto hold_up = hud.onTriggerUp(0.350);
  require(!hold_up.toggle_master && hold_up.toggled_count == 0u,
          "Releasing held Y (>=180ms) must NOT toggle master");
  require(!hud.buildHudState(0.351).visible,
          "HUD must hide immediately after releasing held Y");

  // Hold Y + HUD click -> releasing Y closes menu with no master toggle or linger
  MapCardChordTracker click_hud;
  click_hud.onTriggerDown(10.0);
  click_hud.recordHudClick(3u);
  const auto click_up = click_hud.onTriggerUp(10.250);
  require(!click_up.toggle_master && !click_hud.buildHudState(10.251).visible,
          "Releasing Y after HUD click must close menu without master toggle or linger");

  // cancel() drops pending prefix and held state without emitting
  MapCardChordTracker cancel_hud;
  cancel_hud.onTriggerDown(1.0);
  (void)cancel_hud.onDigitPressed(1u, 10u, 1.02);
  cancel_hud.cancel();
  require(!cancel_hud.isTriggerHeld() &&
              !cancel_hud.onTriggerUp(1.05).toggle_master &&
              cancel_hud.buildHudState(1.05).pending_prefix == 0u,
          "cancel() must drop held state and pending prefix cleanly");

  // Quick tap Y (<180 ms) still toggles master
  MapCardChordTracker tap_hud;
  tap_hud.onTriggerDown(0.0);
  require(tap_hud.onTriggerUp(0.080).toggle_master,
          "Quick tap Y (0.08s < 0.18s) must toggle master");

  // Quick chord post-toggle linger (650 ms)
  MapCardChordTracker linger_hud;
  linger_hud.recordLastToggle(3u, false, 0.0);
  const auto mid = linger_hud.buildHudState(0.649);
  require(mid.visible && mid.last_toggled_slot == 3u && !mid.last_toggled_enabled,
          "HUD must linger before 650ms");
  require(!linger_hud.buildHudState(0.650).visible,
          "HUD must hide at 650ms post-toggle linger");
}

inline void testSlimHeadersAndSlotMapping() {
  ClientDataService cd;
  ItemType grass;
  grass.server_id = grass.client_id = 106;
  grass.group = ItemGroup::Ground;
  grass.name = "grass";

  ItemType tp;
  tp.server_id = tp.client_id = 1949;
  tp.name = "magic forcefield";
  tp.group = ItemGroup::Teleport;
  tp.item_type = ItemTypeEnum::Teleport;

  ItemType door;
  door.server_id = door.client_id = 1628;
  door.name = "closed door";
  door.group = ItemGroup::Door;
  door.item_type = ItemTypeEnum::Door;

  ItemType locker;
  locker.server_id = locker.client_id = 3497;
  locker.name = "locker";
  locker.item_type = ItemTypeEnum::Depot;

  ItemType bag;
  bag.server_id = bag.client_id = 2854;
  bag.name = "backpack";
  bag.group = ItemGroup::Container;
  bag.item_type = ItemTypeEnum::Container;
  bag.volume = 20;

  cd.setItems({grass, tp, door, locker, bag});

  ChunkedMap map;
  map.createNew(128, 128, 1525, toRawOtbmVersion(OtbmVersion::V5), 0, 0);
  auto *tile = map.getOrCreateTile({10, 10, 7});
  auto g = std::make_unique<Item>(106);
  g->setType(cd.getItemTypeByServerId(106));
  tile->setGround(std::move(g));

  // Unset teleport with no other attrs must NOT emit an empty-body card.
  auto tp_unset = std::make_unique<Item>(1949);
  tp_unset->setType(cd.getItemTypeByServerId(1949));
  tile->addItem(std::move(tp_unset));

  auto tp_valid = std::make_unique<Item>(1949);
  tp_valid->setType(cd.getItemTypeByServerId(1949));
  tp_valid->setTeleportDestination({12, 10, 7});
  tile->addItem(std::move(tp_valid));

  auto dp = std::make_unique<Item>(3497);
  dp->setType(cd.getItemTypeByServerId(3497));
  dp->setDepotId(0);
  tile->addItem(std::move(dp));

  auto dr = std::make_unique<Item>(1628);
  dr->setType(cd.getItemTypeByServerId(1628));
  dr->setDoorId(3);
  dr->setActionId(1200);
  tile->addItem(std::move(dr));

  auto bag_aid = std::make_unique<Item>(2854);
  bag_aid->setType(cd.getItemTypeByServerId(2854));
  bag_aid->setActionId(777);
  tile->addItem(std::move(bag_aid));

  auto h = std::make_unique<House>(1);
  h->name = "Slim House";
  h->town_id = 1;
  h->entry_position = Position{10, 11, 7};
  h->addTile({14, 10, 7});
  auto *ht = map.getOrCreateTile({14, 10, 7});
  auto hg = std::make_unique<Item>(106);
  hg->setType(cd.getItemTypeByServerId(106));
  ht->setGround(std::move(hg));
  ht->setHouseId(1);
  map.addHouse(std::move(h));
  map.addTown(1, "SlimTown", Position{16, 10, 7});

  const auto registry = MapCardRegistry::createDefaults();
  require(registry.getMaxRegisteredSlot() == 10u &&
              registry.getRegisteredSlots().size() == 10u,
          "Default registry must expose all 10 builtin slots");

  ViewSettings vs;
  vs.show_tooltips = true;
  MapCardRuntimeFlags flags;
  const MapCardRegion region{.floor = 7, .min_x = 0, .min_y = 0, .max_x = 30, .max_y = 30};
  std::vector<Chunk *> chunks;
  map.getVisibleChunks(region.min_x, region.min_y, region.max_x, region.max_y,
                       region.floor, chunks);
  std::vector<MapCardEntry> out;
  MapCardCollectContext ctx{
      .map = map,
      .client_data = &cd,
      .view_settings = vs,
      .flags = flags,
      .region = region,
      .zoom_tier = MapCardZoomTier::ContainerGrid,
      .visible_chunks = chunks,
      .out_cards = out,
  };
  for (const auto &p : registry.getProviders()) {
    if (p && p->isEnabled(map, vs, flags)) {
      p->collect(ctx);
    }
  }

  size_t tp_count = 0u;
  bool saw_depot = false, saw_door = false, saw_house = false, saw_town = false;
  bool saw_bag_grid_slot = false;
  for (const auto &e : out) {
    if (e.provider_id == TileAttributeCardProvider::kProviderId) {
      if (e.card.headerItemId == 1949u) {
        ++tp_count;
        require(e.filter_slot == BuiltinMapCardSlots::kTeleports &&
                    e.card.subtitle.empty() && e.card.headerRightPill == "#1949",
                "Teleport slim header / slot mismatch");
      } else if (e.card.headerItemId == 3497u) {
        saw_depot = (e.filter_slot == BuiltinMapCardSlots::kDepots &&
                     e.card.subtitle.empty() && e.card.headerRightPill == "#3497");
      } else if (e.card.headerItemId == 1628u) {
        saw_door = (e.filter_slot == BuiltinMapCardSlots::kDoors &&
                    e.card.subtitle.empty() && e.card.headerRightPill == "#1628");
      } else if (e.card.headerItemId == 2854u) {
        saw_bag_grid_slot = (e.filter_slot == BuiltinMapCardSlots::kContainers);
      }
    } else if (e.provider_id == HouseCardProvider::kProviderId) {
      saw_house = (e.filter_slot == BuiltinMapCardSlots::kHouses &&
                   e.card.subtitle.empty() && e.card.headerRightPill == "#1");
    } else if (e.provider_id == TownTempleCardProvider::kProviderId) {
      saw_town = (e.filter_slot == BuiltinMapCardSlots::kTowns &&
                  e.card.subtitle.empty() && e.card.headerRightPill == "#1");
    }
  }

  require(tp_count == 1u,
          "Unset teleport without other attrs must NOT emit a card (only valid teleport emits)");
  require(saw_depot && saw_door && saw_house && saw_town && saw_bag_grid_slot,
          "Expected slim headerRightPill and slot mapping for depot/door/house/town/container");

  std::vector<MapCardEntry> item_tier_out;
  MapCardCollectContext item_ctx{
      .map = map,
      .client_data = &cd,
      .view_settings = vs,
      .flags = flags,
      .region = region,
      .zoom_tier = MapCardZoomTier::Item,
      .visible_chunks = chunks,
      .out_cards = item_tier_out,
  };
  for (const auto &p : registry.getProviders()) {
    if (p && p->isEnabled(map, vs, flags)) {
      p->collect(item_ctx);
    }
  }
  bool saw_bag_item_slot = false;
  for (const auto &e : item_tier_out) {
    if (e.provider_id == TileAttributeCardProvider::kProviderId &&
        e.card.headerItemId == 2854u) {
      saw_bag_item_slot = (e.filter_slot == BuiltinMapCardSlots::kContainers);
    }
  }
  require(saw_bag_item_slot,
          "AID container must stay in slot 4 (kContainers) at Item tier as well as ContainerGrid tier");
}

inline void runAll() {
  testZoomLodBoundaries();
  testTextNormalizationAndUtf8Wrapping();
  testFilterStateAndPersistence();
  testChordTracker();
  testSlimHeadersAndSlotMapping();
}

} // namespace MapCardFilterCases
