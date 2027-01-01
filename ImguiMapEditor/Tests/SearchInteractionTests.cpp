#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Rendering/Selection/SearchTargetSilhouetteBuilder.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/Position.h"
#include "Domain/Search/SearchSessionState.h"
#include "Domain/Search/SearchTypes.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "IO/ISpriteSource.h"
#include "IO/Readers/DatReaderBase.h"
#include "Presentation/Dialogs/SearchClearConfirmController.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/Map/ItemPropertyClearService.h"
#include "Services/Search/SearchResultProjector.h"
#include "Services/Search/SearchSelectionOps.h"
#include "Services/ViewSettings.h"
#include "Tests/SearchLiveTrackingTests.h"
#include "Tests/SearchTestFixtures.h"
#include "Tests/TestEntry.h"

namespace {

using namespace SearchTests;
using MapEditor::Rendering::SearchTargetSilhouetteBuilder;
using MapEditor::Rendering::SearchTargetSilhouetteCache;
using MapEditor::Rendering::SearchTargetSilhouetteRequest;
using MapEditor::Rendering::SearchTargetSilhouetteResult;
using MapEditor::Rendering::SearchTargetSpec;
using MapEditor::Domain::History::HistoryManager;
using MapEditor::Domain::Selection::EntityId;
using MapEditor::Domain::Selection::EntityType;
using MapEditor::Presentation::ClearRequestStatus;
using MapEditor::Presentation::SearchClearConfirmController;
using MapEditor::Services::SpriteManager;
using MapEditor::Services::ViewSettings;
using MapEditor::Services::Map::clearBatchItemProperties;
using MapEditor::Services::Map::inspectClearableItemProperties;
using MapEditor::Services::Search::applyChildClick;
using MapEditor::Services::Search::applyRightClickSelection;
using MapEditor::Services::Search::collectSelectedClearTargets;
using MapEditor::Services::Search::collectSelectedPositions;
using MapEditor::Services::Search::countVisibleSelectedEntries;
using MapEditor::Services::Search::ProjectedRowKind;
using MapEditor::Services::Search::SearchResultProjector;
using MapEditor::Services::Search::selectAllVisibleChildren;
using MapEditor::Services::UserFeedback::FeedbackService;

class SyntheticSpriteSource final : public MapEditor::IO::ISpriteSource {
public:
  void addRect(uint32_t id, uint16_t w, uint16_t h, int x0, int y0, int x1,
               int y1) {
    MapEditor::IO::DecodedSprite sp;
    sp.width = w;
    sp.height = h;
    sp.rgba_data.assign(static_cast<size_t>(w) * h * 4u, 0u);
    for (int y = std::max(0, y0); y < std::min<int>(h, y1); ++y) {
      for (int x = std::max(0, x0); x < std::min<int>(w, x1); ++x) {
        const size_t i = (static_cast<size_t>(y) * w + x) * 4u;
        sp.rgba_data[i + 0] = 255u;
        sp.rgba_data[i + 1] = 255u;
        sp.rgba_data[i + 2] = 255u;
        sp.rgba_data[i + 3] = 255u;
      }
    }
    sprites_[id] = std::move(sp);
    max_id_ = std::max(max_id_, id);
  }

  void addEmpty(uint32_t id, uint16_t w = 32, uint16_t h = 32) {
    MapEditor::IO::DecodedSprite sp;
    sp.width = w;
    sp.height = h;
    sp.rgba_data.assign(static_cast<size_t>(w) * h * 4u, 0u);
    sprites_[id] = std::move(sp);
    max_id_ = std::max(max_id_, id);
  }

  uint32_t getSpriteCount() const override { return max_id_; }
  uint32_t getSignature() const override { return 0x5EA8C401u; }
  bool isTransparent() const override { return true; }

  std::pair<uint16_t, uint16_t>
  getSpriteDimensions(uint32_t id) const override {
    const auto it = sprites_.find(id);
    if (it == sprites_.end()) {
      return {32u, 32u};
    }
    return {it->second.width, it->second.height};
  }

  std::optional<MapEditor::IO::DecodedSprite>
  loadDecodedSprite(uint32_t id) override {
    const auto it = sprites_.find(id);
    if (it == sprites_.end()) {
      return std::nullopt;
    }
    return it->second;
  }

private:
  std::unordered_map<uint32_t, MapEditor::IO::DecodedSprite> sprites_;
  uint32_t max_id_ = 0;
};

[[nodiscard]] bool isAsciiSafe(std::string_view s) noexcept {
  for (unsigned char c : s) {
    if (c >= 0x80u) {
      return false;
    }
  }
  return true;
}

void testSearchSelectionOps() {
  ClientDataService data;
  populateMapTestClientData(data);

  auto addEntry = [](SearchResultGroup &g, Position pos, SearchResultKind kind,
                     uint32_t iid, uint64_t eid, uint16_t aid = 0,
                     uint16_t uid = 0, std::string cname = {}) {
    SearchResultEntry e{};
    e.position = pos;
    e.kind = kind;
    e.item_id = iid;
    e.entity_instance_id = eid;
    e.action_id = aid;
    e.unique_id = uid;
    e.creature_name = std::move(cname);
    g.entries.push_back(std::move(e));
  };

  SearchSessionState state;
  {
    SearchResultGroup g;
    g.item_id = kPlainItemId;
    g.title = "stone pillar";
    g.expanded = true;
    addEntry(g, {10, 10, 7}, SearchResultKind::ActionId, kPlainItemId, 101, 400);
    addEntry(g, {10, 10, 7}, SearchResultKind::UniqueId, kPlainItemId, 102, 0, 500);
    addEntry(g, {12, 10, 7}, SearchResultKind::GenericItem, kPlainItemId, 103);
    state.groups.push_back(std::move(g));
  }
  {
    SearchResultGroup g;
    g.item_id = kBackpackId;
    g.title = "red backpack";
    g.expanded = true;
    addEntry(g, {30, 30, 7}, SearchResultKind::Container, kBackpackId, 301);
    addEntry(g, {35, 35, 7}, SearchResultKind::MissingGround, kBackpackId, 302);
    state.groups.push_back(std::move(g));
  }
  {
    SearchResultGroup g;
    g.key_kind = GroupKeyKind::CreatureName;
    g.title = "Demon";
    g.creature_name = "Demon";
    g.expanded = true;
    addEntry(g, {20, 20, 7}, SearchResultKind::Creature, 0, 201, 0, 0, "Demon");
    state.groups.push_back(std::move(g));
  }
  state.total_matches = 6;
  ++state.results_version;

  SearchResultProjector projector;
  projector.project(state, &data.getItemDefinitionStore());
  const auto rows = projector.rows();
  // Layout: [0]H0, [1](0,0), [2](0,1), [3](0,2), [4]H1, [5](1,0), [6](1,1), [7]H2, [8](2,0)
  require(rows.size() == 9 && rows[0].kind == ProjectedRowKind::GroupHeader &&
              rows[4].kind == ProjectedRowKind::GroupHeader &&
              rows[7].kind == ProjectedRowKind::GroupHeader,
          "expected 3 expanded groups with 6 children");

  // 1. Plain click -> single entry + anchor set
  applyChildClick(state, rows, 1, false, false);
  require(state.selectedEntryCount() == 1 && state.isEntrySelected(0, 0) &&
              state.anchor_group_idx == 0 && state.anchor_child_idx == 0,
          "plain click must select single entry and set anchor");

  // 2. Ctrl+Click -> toggle add & toggle remove without losing others
  applyChildClick(state, rows, 3, true, false);
  require(state.selectedEntryCount() == 2 && state.isEntrySelected(0, 0) &&
              state.isEntrySelected(0, 2) && state.anchor_group_idx == 0 &&
              state.anchor_child_idx == 2,
          "Ctrl+Click must add entry and update anchor");
  applyChildClick(state, rows, 1, true, false);
  require(state.selectedEntryCount() == 1 && !state.isEntrySelected(0, 0) &&
              state.isEntrySelected(0, 2) && state.anchor_child_idx == 0,
          "Ctrl+Click on selected entry must toggle it off");

  // 3. Shift+Click forward across group headers -> skips GroupHeaders, preserves anchor
  applyChildClick(state, rows, 1, false, false); // anchor = row 1 (0,0)
  applyChildClick(state, rows, 6, false, true);  // shift to row 6 (1,1)
  require(state.selectedEntryCount() == 5 && state.isEntrySelected(0, 0) &&
              state.isEntrySelected(0, 1) && state.isEntrySelected(0, 2) &&
              state.isEntrySelected(1, 0) && state.isEntrySelected(1, 1) &&
              !state.isEntrySelected(2, 0) && state.anchor_group_idx == 0 &&
              state.anchor_child_idx == 0 && state.selected_group_idx == 1 &&
              state.selected_child_idx == 1,
          "Shift+Click across groups must select children, skip headers, keep anchor");

  // 4. Shift+Click backward -> replaces range from preserved anchor
  applyChildClick(state, rows, 2, false, true);
  require(state.selectedEntryCount() == 2 && state.isEntrySelected(0, 0) &&
              state.isEntrySelected(0, 1) && state.anchor_child_idx == 0,
          "Shift+Click shrink must replace selection from preserved anchor");

  // 5. Ctrl+Shift+Click -> additive union range preserving prior selection
  applyChildClick(state, rows, 8, true, false); // toggle (2,0) + anchor=(2,0)
  applyChildClick(state, rows, 6, true, true);  // union [6..8] skipping H2
  require(state.selectedEntryCount() == 4 && state.isEntrySelected(0, 0) &&
              state.isEntrySelected(0, 1) && state.isEntrySelected(1, 1) &&
              state.isEntrySelected(2, 0) && state.anchor_group_idx == 2 &&
              state.anchor_child_idx == 0,
          "Ctrl+Shift+Click must union contiguous range while preserving anchor");

  // 6. RMB preservation when clicking inside multi-selection vs outside
  applyRightClickSelection(state, 0, 1);
  require(state.selectedEntryCount() == 4,
          "RMB on already-selected child must preserve multi-selection");
  applyRightClickSelection(state, 1, 0);
  require(state.selectedEntryCount() == 1 && state.isEntrySelected(1, 0),
          "RMB on unselected child must collapse to that single child");

  // 7. Ctrl+A selects all visible children + deduped positions & clearable targets
  const size_t all_count = selectAllVisibleChildren(state, rows);
  require(all_count == 6 && state.selectedEntryCount() == 6 &&
              countVisibleSelectedEntries(state, rows) == 6,
          "Ctrl+A must select all 6 visible child rows");

  std::vector<Position> positions;
  collectSelectedPositions(state, rows, positions);
  require(positions.size() == 5 && positions[0] == Position{10, 10, 7} &&
              positions[1] == Position{12, 10, 7} &&
              positions[2] == Position{30, 30, 7} &&
              positions[3] == Position{35, 35, 7} &&
              positions[4] == Position{20, 20, 7},
          "collectSelectedPositions must dedupe shared tiles in visual order");

  std::vector<std::pair<Position, uint64_t>> clear_targets;
  collectSelectedClearTargets(state, rows, clear_targets);
  require(clear_targets.size() == 4 && clear_targets[0].second == 101 &&
              clear_targets[1].second == 102 && clear_targets[2].second == 103 &&
              clear_targets[3].second == 301,
          "collectSelectedClearTargets must exclude Creature and MissingGround");

  // Collapsing group 1 hides its rows from visible selection counts/collections
  state.groups[1].expanded = false;
  projector.project(state, &data.getItemDefinitionStore());
  require(countVisibleSelectedEntries(state, projector.rows()) == 4,
          "collapsed group children must not be counted as visible selection");
  collectSelectedClearTargets(state, projector.rows(), clear_targets);
  require(clear_targets.size() == 3,
          "collapsed group children must not be collected for clearing");

  // clearResults / applyResults clear selection & anchor
  state.clearResults();
  require(state.selectedEntryCount() == 0 && state.anchor_group_idx == -1 &&
              state.anchor_child_idx == -1,
          "clearResults must reset multi-selection and anchor");
}

void testInspectClearableAndConfirmController() {
  ClientDataService data;
  populateMapTestClientData(data);
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  HistoryManager history;

  const Position p1{10, 10, 7};
  const Position p2{12, 10, 7};
  const Position p3{14, 10, 7};
  setTileGround(map, data, p1);
  setTileGround(map, data, p2);
  setTileGround(map, data, p3);

  // Tile 1: non-empty container with AID + nested child with UID + clean item
  auto bp = makeTypedItem(data, kBackpackId);
  bp->setActionId(111);
  auto child = makeTypedItem(data, kPickupItemId);
  child->setUniqueId(222);
  bp->addContainerItem(std::move(child));
  map.getOrCreateTile(p1)->addItemDirect(std::move(bp));
  const Item *live_bp = map.getTile(p1)->getItem(0);
  const uint64_t bp_id = live_bp->getInstanceId();
  const uint64_t child_id = live_bp->getContainerItems()[0]->getInstanceId();

  Item *clean_item = addTileItem(map, data, p1, kPlainItemId, 4);
  clean_item->setCharges(3);
  const uint64_t clean_id = clean_item->getInstanceId();

  // Tile 2: writeable item with text + description
  Item *note = addTileItem(map, data, p2, kWriteableId);
  note->setText("Read me");
  note->setDescription("Old paper");
  const uint64_t note_id = note->getInstanceId();

  // Tile 3: item with UID only
  Item *uid_item = addTileItem(map, data, p3, kPlainItemId);
  uid_item->setUniqueId(777);
  const uint64_t uid_id = uid_item->getInstanceId();

  // Inspect mixed targets: parent + nested child + duplicate + clean + stale
  const std::vector<std::pair<Position, uint64_t>> mixed_targets = {
      {p1, bp_id},   {p1, child_id}, {p1, bp_id},     {p1, clean_id},
      {p2, note_id}, {p3, uid_id},   {p3, 0xBADBEEF},
  };
  const auto summary = inspectClearableItemProperties(map, mixed_targets);
  require(summary.clearable_items == 3 && summary.affected_tiles == 3 &&
              summary.non_empty_containers == 1 && summary.items_with_aid == 1 &&
              summary.items_with_uid == 1 &&
              summary.items_with_text_or_desc == 1 &&
              summary.live_items_found == 4,
          "inspectClearableItemProperties must dedupe and subsume nested children");

  // Clean-only & stale-only summaries
  const std::vector<std::pair<Position, uint64_t>> clean_only = {{p1, clean_id}};
  const auto clean_sum = inspectClearableItemProperties(map, clean_only);
  require(clean_sum.clearable_items == 0 && clean_sum.live_items_found == 1,
          "clean live item must report live_items_found=1, clearable_items=0");

  const std::vector<std::pair<Position, uint64_t>> stale_only = {{p1, 999999ULL}};
  const auto stale_sum = inspectClearableItemProperties(map, stale_only);
  require(stale_sum.clearable_items == 0 && stale_sum.live_items_found == 0,
          "stale item must report live_items_found=0, clearable_items=0");

  // SearchClearConfirmController status + warning copy + cancel/cancelIfSession
  FeedbackService feedback;
  SearchClearConfirmController ctrl;

  require(ctrl.requestClear({.feedback = nullptr, .map = &map, .session_id = 1,
                             .targets = mixed_targets}) ==
              ClearRequestStatus::InvalidContext &&
              !ctrl.hasPending(),
          "null feedback sink must return InvalidContext");

  require(ctrl.requestClear({.feedback = &feedback, .map = &map, .session_id = 1,
                             .targets = clean_only}) ==
              ClearRequestStatus::NothingClearable &&
              !ctrl.hasPending(),
          "clean item must return NothingClearable without pending state");

  require(ctrl.requestClear({.feedback = &feedback, .map = &map, .session_id = 1,
                             .targets = stale_only}) ==
              ClearRequestStatus::TargetsMissing &&
              !ctrl.hasPending(),
          "missing target must return TargetsMissing without pending state");

  require(ctrl.requestClear({.feedback = &feedback,
                             .map = &map,
                             .history = &history,
                             .session_id = 42,
                             .targets = mixed_targets,
                             .scope_label = "Selected Items",
                             .operation_label = "Clear Selected Item Properties",
                             .is_single_item = false}) ==
              ClearRequestStatus::OpenedDialog &&
              ctrl.hasPending() && ctrl.pendingSessionId() == 42 &&
              feedback.hasPendingModals(),
          "clearable targets must arm pending request bound to SessionID 42");

  // Session-scoped cancel must ignore mismatched SessionID and clear matching ID
  ctrl.cancelIfSession(99);
  require(ctrl.hasPending() && ctrl.pendingSessionId() == 42 &&
              feedback.hasPendingModals(),
          "cancelIfSession with different ID must keep pending request");
  ctrl.cancelIfSession(42);
  require(!ctrl.hasPending() && ctrl.pendingSessionId() == 0 &&
              !feedback.hasPendingModals(),
          "cancelIfSession with matching ID must clear pending request and expire modal");

  // Unconditional cancel
  require(ctrl.requestClear({.feedback = &feedback,
                             .map = &map,
                             .history = &history,
                             .session_id = 7,
                             .targets = {{p2, note_id}},
                             .scope_label = "letter",
                             .operation_label = "Clear Item Properties",
                             .is_single_item = true}) ==
              ClearRequestStatus::OpenedDialog &&
              ctrl.hasPending() && feedback.hasPendingModals(),
          "single clearable target must enqueue confirmation choice");
  ctrl.cancel();
  require(!ctrl.hasPending() && !feedback.hasPendingModals(),
          "cancel() must clear pending request and expire modal");

  // Verify ASCII-safe warning copy for single, multi-select, and group scopes
  const std::string single_msg = SearchClearConfirmController::formatWarningMessage(
      {.clearable_items = 1, .affected_tiles = 1, .non_empty_containers = 1},
      "red backpack", true, &p1);
  require(isAsciiSafe(single_msg) &&
              single_msg.find("red backpack") != std::string::npos &&
              single_msg.find("[10, 10, 7]") != std::string::npos &&
              single_msg.find("1 non-empty container will be emptied") !=
                  std::string::npos &&
              single_msg.find("Ctrl+Z") != std::string::npos,
          "single-item warning copy must be ASCII-safe with container & undo note");

  const std::string multi_msg = SearchClearConfirmController::formatWarningMessage(
      summary, "Selected Items", false, nullptr);
  require(isAsciiSafe(multi_msg) &&
              multi_msg.find("3 selected items across 3 tiles") !=
                  std::string::npos &&
              multi_msg.find("Action ID (AID) (1 item)") != std::string::npos &&
              multi_msg.find("Unique ID (UID) (1 item)") != std::string::npos &&
              multi_msg.find("Text / Description (1 item)") !=
                  std::string::npos &&
              multi_msg.find("1 non-empty container will be emptied") !=
                  std::string::npos,
          "multi-select warning copy must show counts and field breakdown");

  const std::string group_msg = SearchClearConfirmController::formatWarningMessage(
      summary, "stone pillar", false, nullptr);
  require(isAsciiSafe(group_msg) &&
              group_msg.find("in group \"stone pillar\"") != std::string::npos,
          "group warning copy must include group title");

  // Verify inspect count matches actual clearBatchItemProperties 1:1 + custom label
  const auto clear_res = clearBatchItemProperties(
      map, &history, mixed_targets, "Clear Selected Item Properties");
  require(clear_res.items_cleared == summary.clearable_items &&
              clear_res.mutated_positions.size() == summary.affected_tiles,
          "inspectClearableItemProperties must match clearBatchItemProperties 1:1");
  const std::string undone =
      history.undo(&map, &data.getItemDefinitionStore());
  require(undone == "Clear Selected Item Properties",
          "custom operation_label must propagate to HistoryManager::undo()");
}

void testSearchCanvasPulseLifecycle() {
  SearchSessionState state;
  require(!state.canvasPulse().active && state.canvasPulse().epoch == 0,
          "canvas pulse must start inactive at epoch 0");

  state.selectSingleEntry(0, 2);
  state.armCanvasPulse({100, 200, 7}, 555u, kPlainItemId,
                       SearchResultKind::ActionId);
  require(state.canvasPulse().active &&
              state.canvasPulse().position == Position{100, 200, 7} &&
              state.canvasPulse().entity_instance_id == 555u &&
              state.canvasPulse().item_id == kPlainItemId &&
              state.canvasPulse().kind == SearchResultKind::ActionId &&
              state.canvasPulse().epoch == 1,
          "armCanvasPulse must populate target fields and bump epoch");

  // Dismiss preserves selection row & epoch
  state.dismissCanvasPulse();
  require(!state.canvasPulse().active && state.canvasPulse().epoch == 1 &&
              state.selectedEntryCount() == 1 && state.isEntrySelected(0, 2),
          "dismissCanvasPulse must stop pulsing without losing panel selection");

  // Re-arming the same entry bumps epoch monotonically
  state.armCanvasPulse({100, 200, 7}, 555u, kPlainItemId,
                       SearchResultKind::ActionId);
  require(state.canvasPulse().active && state.canvasPulse().epoch == 2,
          "re-arming same entry must bump epoch and reactivate pulse");

  // clearResults & applyResults both dismiss pulse
  state.clearResults();
  require(!state.canvasPulse().active, "clearResults must dismiss active pulse");

  state.armCanvasPulse({10, 20, 6}, 777u, kBackpackId,
                       SearchResultKind::Container);
  require(state.canvasPulse().active, "pulse must arm before applyResults");
  state.applyResults({}, 10u);
  require(!state.canvasPulse().active, "applyResults must dismiss active pulse");
}

void testSearchTargetSilhouetteBuilder() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  constexpr uint32_t kSprGround = 101;
  constexpr uint32_t kSprSmallCoin = 102;  // 8x8 centered (64 opaque px)
  constexpr uint32_t kSprSolidCover = 103; // 32x32 full opaque (occludes coin)
  constexpr uint32_t kSprBackpack = 104;   // 20x20 rect
  constexpr uint32_t kSprInvisible = 105;  // 0 opaque px
  constexpr uint32_t kSprDemon = 106;      // 24x24 creature sprite

  src->addRect(kSprGround, 32, 32, 0, 0, 32, 32);
  src->addRect(kSprSmallCoin, 32, 32, 12, 12, 20, 20);
  src->addRect(kSprSolidCover, 32, 32, 0, 0, 32, 32);
  src->addRect(kSprBackpack, 32, 32, 6, 6, 26, 26);
  src->addEmpty(kSprInvisible, 32, 32);
  src->addRect(kSprDemon, 32, 32, 4, 4, 28, 28);

  ClientDataService cd;
  constexpr uint16_t kSilGround = 100;
  constexpr uint16_t kSilCoin = 200;
  constexpr uint16_t kSilCover = 201;
  constexpr uint16_t kSilBackpack = 202;
  constexpr uint16_t kSilKey = 203;
  constexpr uint16_t kSilInvisible = 204;
  constexpr uint16_t kDemonLookType = 35;

  auto mkDef = [](uint16_t sid, uint32_t spr, std::string name,
                  ItemGroup group = ItemGroup::None,
                  ItemTypeEnum type = ItemTypeEnum::None) {
    MapEditor::Domain::ItemDefinition d;
    d.server_id = sid;
    d.client_id = sid;
    d.name = std::move(name);
    d.group = group;
    d.item_type = type;
    d.sprite_ids = {spr};
    return d;
  };
  cd.getMutableItemDefinitionStore().setItems({
      mkDef(kSilGround, kSprGround, "grass", ItemGroup::Ground),
      mkDef(kSilCoin, kSprSmallCoin, "gold coin"),
      mkDef(kSilCover, kSprSolidCover, "heavy chest"),
      mkDef(kSilBackpack, kSprBackpack, "backpack", ItemGroup::Container,
            ItemTypeEnum::Container),
      mkDef(kSilKey, kSprSmallCoin, "brass key"),
      mkDef(kSilInvisible, kSprInvisible, "invisible tile"),
  });

  // Register Demon outfit (4 directions x 1 frame)
  MapEditor::IO::ClientItem demon_outfit;
  demon_outfit.id = kDemonLookType;
  demon_outfit.width = 1;
  demon_outfit.height = 1;
  demon_outfit.layers = 1;
  demon_outfit.pattern_x = 4;
  demon_outfit.pattern_y = 1;
  demon_outfit.pattern_z = 1;
  demon_outfit.frames = 1;
  demon_outfit.sprite_ids = {kSprDemon, kSprDemon, kSprDemon, kSprDemon};
  cd.registerOutfitData(std::move(demon_outfit));
  cd.addMissingCreatureType("Demon", false)->outfit.lookType = kDemonLookType;

  // Deliberately DO NOT pre-load alpha masks -> tests Frame-1 cold-jump decode!
  SpriteManager sm(src, true);
  ViewSettings vs;
  vs.show_all_floors = false;
  vs.show_creatures = true;
  vs.animate_items = false;
  vs.animate_creatures = false;

  ChunkedMap map;
  map.createNew(64, 64, 1098);

  SearchTargetSilhouetteCache target_cache;
  const auto buildTarget = [&](const Position &pos, uint64_t eid, uint32_t iid,
                               bool is_creature, uint64_t epoch) {
    return SearchTargetSilhouetteBuilder::updateCached(
        {
            .map = &map,
            .client_data = &cd,
            .sprite_manager = &sm,
            .view_settings = &vs,
            .target = {.position = pos,
                       .entity_instance_id = eid,
                       .item_id = iid,
                       .is_creature = is_creature,
                       .epoch = epoch},
            .active_floor = 7,
            .zoom = 1.0f,
        },
        target_cache);
  };
  using Res = SearchTargetSilhouetteResult::Resolution;

  // 1. Top-level item (cold jump -> pre-decodes sprite on Frame 1)
  const Position p_item{10, 10, 7};
  setTileGround(map, cd, p_item, kSilGround);
  Item *coin = addTileItem(map, cd, p_item, kSilCoin);
  {
    const auto res = buildTarget(p_item, coin->getInstanceId(), kSilCoin, false, 1);
    require(res.resolution == Res::ItemOrCreatureOutline &&
                !res.is_xray_fallback && !res.resolved_from_container &&
                res.resolved_entity == EntityId{p_item, EntityType::Item, 0u} &&
                res.visible_pixel_count == 64u && res.mask.isValid(),
            "top-level item must build crisp 64px non-xray silhouette on Frame 1");
  }

  // 2. Nested container item -> resolves to outer top-level container item
  const Position p_cont{12, 10, 7};
  setTileGround(map, cd, p_cont, kSilGround);
  auto bp = makeTypedItem(cd, kSilBackpack);
  auto inner_bp = makeTypedItem(cd, kSilBackpack);
  inner_bp->addContainerItem(makeTypedItem(cd, kSilKey));
  bp->addContainerItem(std::move(inner_bp));
  map.getOrCreateTile(p_cont)->addItemDirect(std::move(bp));
  const uint64_t nested_key_id =
      map.getTile(p_cont)->getItem(0)->getContainerItems()[0]
          ->getContainerItems()[0]->getInstanceId();
  {
    const auto res = buildTarget(p_cont, nested_key_id, kSilKey, false, 2);
    require(res.resolution == Res::ItemOrCreatureOutline &&
                !res.is_xray_fallback && res.resolved_from_container &&
                res.resolved_entity == EntityId{p_cont, EntityType::Item, 0u} &&
                res.visible_pixel_count == 400u && res.mask.isValid(),
            "nested container item must resolve to outer 20x20 container silhouette");
  }

  // 3. Creature outfit silhouette
  const Position p_cr{14, 10, 7};
  setTileGround(map, cd, p_cr, kSilGround);
  Outfit demon_out{};
  demon_out.lookType = kDemonLookType;
  Creature *demon = setTileCreature(map, p_cr, "Demon", false, 60, 2, demon_out);
  {
    const auto res =
        buildTarget(p_cr, demon->getInstanceId(), kDemonLookType, true, 3);
    require(res.resolution == Res::ItemOrCreatureOutline &&
                !res.is_xray_fallback &&
                res.resolved_entity == EntityId{p_cr, EntityType::Creature, 0u} &&
                res.visible_pixel_count == 576u && res.mask.isValid(),
            "creature target must build 24x24 outfit silhouette");
  }

  // 4. Buried item underneath full opaque cover -> automatic X-ray fallback
  const Position p_buried{16, 10, 7};
  setTileGround(map, cd, p_buried, kSilGround);
  Item *buried_coin = addTileItem(map, cd, p_buried, kSilCoin);
  addTileItem(map, cd, p_buried, kSilCover);
  require(sm.ensureAlphaMaskLoaded(kSprSolidCover),
          "preload cover mask so Pass 1 sees foreground occlusion");
  {
    const auto &res =
        buildTarget(p_buried, buried_coin->getInstanceId(), kSilCoin, false, 4);
    size_t xray_vis = 0;
    size_t xray_occ = 0;
    for (const uint8_t b : res.mask.packed_r8) {
      if ((b & MapEditor::Rendering::UnifiedMaskData::kBitVisible) != 0u) {
        ++xray_vis;
      }
      if ((b & MapEditor::Rendering::UnifiedMaskData::kBitOccluded) != 0u) {
        ++xray_occ;
      }
    }
    require(res.resolution == Res::ItemOrCreatureOutline &&
                res.is_xray_fallback && res.visible_pixel_count == 0u &&
                res.unoccluded_pixel_count == 64u && res.mask.isValid() &&
                xray_vis == 64u && xray_occ == 0u,
            "buried item must fall back to unoccluded 64px X-ray GPU mask");
  }

  // 5. FallbackTileOutline (synthetic/spawn/invisible live) vs Resolution::None (stale ID)
  const Position p_spawn{18, 10, 7};
  Spawn *sp = setTileSpawn(map, p_spawn, 2);
  const auto checkFallback = [&](const Position &pos, uint64_t eid,
                                 uint32_t iid, std::string_view label) {
    const auto res = buildTarget(pos, eid, iid, false, 5);
    require(res.resolution == Res::FallbackTileOutline,
            std::string(label) + ": expected FallbackTileOutline");
  };
  checkFallback(p_spawn, sp->getInstanceId(), 0u, "Spawn-only MissingGround");
  checkFallback({20, 10, 7}, 0u, 0u, "Empty unallocated tile");

  const auto stale_on_tile = buildTarget(p_item, 0xDEADBEEFULL, kSilCoin, false, 5);
  require(stale_on_tile.resolution == Res::None,
          "Stale entity_instance_id on existing tile must resolve to None");
  const auto stale_on_empty = buildTarget({20, 10, 7}, 0xDEADBEEFULL, kSilCoin, false, 5);
  require(stale_on_empty.resolution == Res::None,
          "Stale entity_instance_id on unallocated tile must resolve to None");

  const Position p_invis{22, 10, 7};
  setTileGround(map, cd, p_invis, kSilGround);
  Item *invis = addTileItem(map, cd, p_invis, kSilInvisible);
  checkFallback(p_invis, invis->getInstanceId(), kSilInvisible,
                "Invisible technical item (0 opaque px)");

  // 6. updateCached steady-state cache hit & invalidation on epoch bump
  SearchTargetSilhouetteCache cache;
  SearchTargetSilhouetteRequest cached_req{
      .map = &map,
      .client_data = &cd,
      .sprite_manager = &sm,
      .view_settings = &vs,
      .target = {.position = p_item,
                 .entity_instance_id = coin->getInstanceId(),
                 .item_id = kSilCoin,
                 .epoch = 10},
      .active_floor = 7,
      .zoom = 1.0f,
      .map_mutation_epoch = 1u,
  };
  const uint64_t rev1 =
      SearchTargetSilhouetteBuilder::updateCached(cached_req, cache)
          .mask.revision;
  const uint64_t rev2 =
      SearchTargetSilhouetteBuilder::updateCached(cached_req, cache)
          .mask.revision;
  require(rev1 != 0u && rev2 == rev1,
          "steady-state updateCached must reuse cached mask without rebuild");

  cached_req.map_mutation_epoch = 2u;
  const uint64_t rev3 =
      SearchTargetSilhouetteBuilder::updateCached(cached_req, cache)
          .mask.revision;
  require(rev3 > rev2, "map_mutation_epoch change must invalidate cache");

  cache.clear();
  require(!cache.has_key && !cache.result.mask.isValid(),
          "cache.clear() must reset cached state");
}

} // namespace

TME_TEST_MAIN(SearchInteractionTests) {
  try {
    testSearchSelectionOps();
    testInspectClearableAndConfirmController();
    testSearchCanvasPulseLifecycle();
    testSearchTargetSilhouetteBuilder();
    SearchLiveTrackingTests::testMoveUndoRedoAndLiveTracking();
    SearchLiveTrackingTests::testMissingGroundLiveTracking();
    SearchLiveTrackingTests::testCopyPasteAndDeleteRecreateAbaSafety();
    SearchLiveTrackingTests::testSmartPulseCurveAndImGuiFallbackGeometry();
    SearchLiveTrackingTests::testContextMenuSearchOnMap();
    std::cout << "SearchInteractionTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "SearchInteractionTests FAILED: " << ex.what() << '\n';
    return 1;
  }
}
