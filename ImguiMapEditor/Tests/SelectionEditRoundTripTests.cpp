#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Rendering/Selection/MagicWandSelector.h"
#include "Rendering/Selection/SmartSelectionStrategy.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/CopyBuffer.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapInstance.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/ClipboardService.h"
#include "Services/ConfigService.h"
#include "Services/Map/MapEditingService.h"
#include "Services/Preview/DragPreviewProvider.h"
#include "Services/Selection/SelectionActions.h"
#include "Services/Selection/SelectionService.h"
#include "Services/SettingsRegistry.h"
#include "Tests/TestEntry.h"
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {

using MapEditor::Services::ClipboardService;
using MapEditor::AppLogic::EditorSession;
using MapEditor::Domain::ChunkedMap;
using MapEditor::Domain::CopyBuffer;
using MapEditor::Domain::Creature;
using MapEditor::Domain::Item;
using MapEditor::Domain::ItemGroup;
using MapEditor::Domain::ItemType;
using MapEditor::Domain::MapInstance;
using MapEditor::Domain::Position;
using MapEditor::Domain::SelectionFloorScope;
using MapEditor::Domain::SelectionSettings;
using MapEditor::Domain::Spawn;
using MapEditor::Domain::History::ActionType;
using MapEditor::Domain::History::HistoryManager;
using MapEditor::Domain::Selection::SelectionEntry;
using MapEditor::Services::ConfigService;
using MapEditor::Services::MapEditingService;
using MapEditor::Services::SettingsRegistry;
using MapEditor::Services::Preview::DragPreviewProvider;
using MapEditor::Services::Selection::SelectionActions;
using MapEditor::Services::Selection::SelectionService;

void require(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void testZeroUafAcrossSelectMutateUndoRedoDelete() {
  auto map = std::make_unique<ChunkedMap>(); map->createNew(64, 64, 1098);
  const Position p{5, 5, 7};
  auto *tile = map->getOrCreateTile(p);
  tile->setGround(std::make_unique<Item>(100));
  tile->addItem(std::make_unique<Item>(201)); tile->addItem(std::make_unique<Item>(202));
  EditorSession session(std::make_unique<MapInstance>(std::move(map)), 1);
  auto &sel = session.getSelectionService(); auto &hist = session.getHistoryManager(); ChunkedMap *m = session.getMap();
  sel.addEntity(SelectionEntry::forGround(p, 100u)); sel.addEntity(SelectionEntry::forItem(p, 1u, 202u));

  hist.beginOperation("Replace top item", ActionType::Other, &sel);
  hist.recordTileBefore(p, m->getTile(p));
  m->getTile(p)->removeItem(1); m->getTile(p)->addItem(std::make_unique<Item>(299));
  hist.endOperation(m, &sel);

  require(!hist.undo(m, nullptr, &sel).empty(), "undo failed");
  require(sel.isGroundSelected(p) && sel.isItemSelected(p, 1), "selection should survive undo without dangling pointers");
  require(m->getTile(p)->getItem(1)->getServerId() == 202, "undo should restore item 202");
  require(!hist.redo(m, nullptr, &sel).empty(), "redo failed");
  require(m->getTile(p)->getItem(1)->getServerId() == 299 && sel.isItemSelected(p, 1), "redo should restore item 299 and selection");

  session.deleteSelection();
  require(sel.isEmpty(), "deleteSelection must clear selection");
  const auto *after_del = m->getTile(p);
  require(after_del != nullptr && !after_del->hasGround(), "ground should be deleted");
  require(after_del->getItemCount() == 1 && after_del->getItem(0)->getServerId() == 201, "unselected item 201 must survive deleteSelection");
  require(!hist.undo(m, nullptr, &sel).empty(), "undo delete failed");
  require(m->getTile(p)->hasGround() && m->getTile(p)->getItemCount() == 2, "undo delete must restore ground and deleted item");
  require(sel.isGroundSelected(p) && sel.isItemSelected(p, 1), "undo delete must restore pre-delete selection");
}

void testMoveGroundMultiItemOrderDzMergeAndUndoRedo() {
  ChunkedMap map; map.createNew(64, 64, 1098);
  SelectionService sel; HistoryManager hist; MapEditingService editor;
  const Position p0{10, 10, 7}, p1{11, 10, 7}, p2{12, 10, 7};
  auto *t0 = map.getOrCreateTile(p0);
  t0->setGround(std::make_unique<Item>(101));
  t0->addItem(std::make_unique<Item>(201)); t0->addItem(std::make_unique<Item>(202)); t0->addItem(std::make_unique<Item>(203));
  map.getOrCreateTile(p1)->setGround(std::make_unique<Item>(102));
  sel.selectTile(&map, p0); sel.addEntity(SelectionEntry::forGround(p1, 102u));
  std::vector<Position> affected;
  MapEditingService::MoveOptions opts; opts.merge_move = false; opts.out_affected_tiles = &affected;

  require(editor.moveItems(&map, sel, hist, 1, 0, 0, opts), "chain move should succeed");
  require(!affected.empty(), "out_affected_tiles must be populated");
  require(map.getTile(p1) && map.getTile(p1)->hasGround() && map.getTile(p1)->getGround()->getServerId() == 101, "p0 ground must land on p1 without being wiped by p1->p2");
  require(map.getTile(p2) && map.getTile(p2)->hasGround() && map.getTile(p2)->getGround()->getServerId() == 102, "p1 ground must land on p2");
  require(map.getTile(p1)->getItemCount() == 3 && map.getTile(p1)->getItem(0)->getServerId() == 201 &&
          map.getTile(p1)->getItem(1)->getServerId() == 202 && map.getTile(p1)->getItem(2)->getServerId() == 203,
          "multi-item move must preserve ascending stack order [201,202,203]");
  require(sel.isGroundSelected(p1) && sel.isGroundSelected(p2) && sel.isItemSelected(p1, 0) &&
          sel.isItemSelected(p1, 1) && sel.isItemSelected(p1, 2), "selection must follow moved entities");

  require(!hist.undo(&map, nullptr, &sel).empty(), "undo move failed");
  require(map.getTile(p0)->getGround()->getServerId() == 101 && map.getTile(p0)->getItemCount() == 3 &&
          map.getTile(p1)->getGround()->getServerId() == 102, "undo move did not restore original tiles");
  require(sel.isGroundSelected(p0) && sel.isGroundSelected(p1) && !sel.isGroundSelected(p2), "undo move did not restore pre-move selection");
  require(!hist.redo(&map, nullptr, &sel).empty(), "redo move failed");
  require(sel.isGroundSelected(p1) && sel.isGroundSelected(p2), "redo move did not restore post-move selection");

  require(editor.moveItems(&map, sel, hist, 0, 0, -1, opts), "dz move should succeed");
  const Position p1_up{11, 10, 6}, p2_up{12, 10, 6};
  require(map.getTile(p1_up) && map.getTile(p1_up)->getItemCount() == 3 && map.getTile(p2_up) && map.getTile(p2_up)->hasGround(), "dz move did not transfer tiles to floor 6");

  sel.clear();
  const Position src_pos{30, 30, 7}, dst_pos{31, 30, 7};
  map.getOrCreateTile(src_pos)->setGround(std::make_unique<Item>(111));
  map.getOrCreateTile(dst_pos)->setGround(std::make_unique<Item>(222));
  sel.addEntity(SelectionEntry::forGround(src_pos, 111u));
  MapEditingService::MoveOptions merge_opts; merge_opts.merge_move = true;
  editor.moveItems(&map, sel, hist, 1, 0, 0, merge_opts);
  require(map.getTile(dst_pos)->getGround()->getServerId() == 222, "merge_move=true must preserve existing destination ground");
  require(map.getTile(src_pos)->hasGround() && map.getTile(src_pos)->getGround()->getServerId() == 111, "merge_move=true must not destroy colliding source ground");
}

void testClipboardCutCopyPasteAndMergePaste() {
  ChunkedMap map; map.createNew(64, 64, 1098);
  CopyBuffer buffer; ClipboardService clipboard(buffer); SelectionService sel; HistoryManager hist;
  ItemType ground_t; ground_t.server_id = 100; ground_t.group = ItemGroup::Ground;
  const Position src{10, 10, 7};
  auto *tile = map.getOrCreateTile(src);
  auto g = std::make_unique<Item>(100); g->setType(&ground_t); tile->setGround(std::move(g));
  tile->addItem(std::make_unique<Item>(201)); tile->addItem(std::make_unique<Item>(202));
  Creature cr; cr.name = "Orc"; cr.direction = 1; tile->setCreature(std::make_unique<Creature>(cr));
  Spawn sp; sp.radius = 3; tile->setSpawn(std::make_unique<Spawn>(sp));

  sel.addEntity(SelectionEntry::forCreature(src)); sel.addEntity(SelectionEntry::forSpawn(src));
  require(clipboard.cut(&map, sel, &hist) == 1, "creature/spawn cut failed");
  require(!tile->hasCreature() && !tile->hasSpawn(), "cut must remove creature and spawn");
  require(tile->hasGround() && tile->getItemCount() == 2, "creature/spawn-only cut must preserve tile ground and items");
  require(hist.canUndo(), "ClipboardService::cut() must record undo history");
  require(!hist.undo(&map, nullptr, &sel).empty(), "undo cut failed");
  require(map.getTile(src)->hasCreature() && map.getTile(src)->hasSpawn(), "undo cut must restore creature and spawn");

  sel.clear(); sel.selectTile(&map, src);
  require(clipboard.copy(&map, sel) == 1, "copy failed");
  const Position dst{20, 20, 7};
  ClipboardService::PasteOptions paste_opts; paste_opts.merge_paste = false; paste_opts.select_pasted = true;
  require(ClipboardService::commitTiles(clipboard.getBuffer().getTiles(), &map, &sel, &hist, dst, paste_opts) == 1, "commitTiles failed");
  const auto *dt = map.getTile(dst);
  require(dt != nullptr && dt->hasGround() && dt->getGround()->getServerId() == 100, "commitTiles did not paste ground");
  require(dt->getItemCount() == 2 && dt->getItem(0)->getServerId() == 201 && dt->getItem(1)->getServerId() == 202, "commitTiles must preserve ascending stack order [201, 202]");
  require(dt->hasCreature() && dt->getCreature()->direction == 1, "commitTiles must preserve creature direction");
  require(dt->hasSpawn() && dt->getSpawn()->radius == 3, "commitTiles must preserve spawn radius");

  const Position dst_merge{25, 25, 7};
  auto *mt = map.getOrCreateTile(dst_merge);
  mt->setGround(std::make_unique<Item>(555));
  Creature existing_cr; existing_cr.name = "Dragon"; mt->setCreature(std::make_unique<Creature>(existing_cr));
  ClipboardService::PasteOptions merge_paste_opts; merge_paste_opts.merge_paste = true;
  ClipboardService::commitTiles(clipboard.getBuffer().getTiles(), &map, &sel, &hist, dst_merge, merge_paste_opts);
  require(mt->getGround()->getServerId() == 555, "merge_paste=true must preserve existing ground");
  require(mt->getCreature()->name == "Dragon", "merge_paste=true must preserve existing creature");
  require(mt->getItemCount() == 2, "merge_paste=true should still append pasted items");
}

void testDragPreviewNoDoubleStacking() {
  ChunkedMap map; map.createNew(64, 64, 1098);
  const Position p{12, 12, 7};
  auto *tile = map.getOrCreateTile(p);
  tile->setGround(std::make_unique<Item>(100));
  tile->addItem(std::make_unique<Item>(201)); tile->addItem(std::make_unique<Item>(202));
  SelectionService sel; sel.addEntity(SelectionEntry::forGround(p, 100u));
  DragPreviewProvider ground_only(sel, &map, p);
  require(ground_only.getTiles().size() == 1 && ground_only.getTiles()[0].items.size() == 1 &&
          ground_only.getTiles()[0].items[0].itemId == 100, "Ground-only drag preview must NOT include unselected stacked items");
  sel.addEntity(SelectionEntry::forItem(p, 1u, 202u)); sel.addEntity(SelectionEntry::forItem(p, 0u, 201u));
  DragPreviewProvider full_tile(sel, &map, p);
  require(full_tile.getTiles().size() == 1, "expected 1 grouped preview tile");
  const auto &items = full_tile.getTiles()[0].items;
  require(items.size() == 3 && items[0].itemId == 100 && items[1].itemId == 201 && items[2].itemId == 202,
          "DragPreviewProvider must not double-stack and must keep ascending order");
}

void testSelectionSettingsTomlRoundTrip() {
  // Verify struct defaults first
  const SelectionSettings defaults;
  require(defaults.hover_highlight,
          "SelectionSettings::hover_highlight MUST default to true");
  require(defaults.compensated && defaults.border_is_ground &&
              defaults.borderize_drag && defaults.borderize_paste &&
              !defaults.merge_move && !defaults.merge_paste &&
              defaults.borderize_drag_threshold == 6000 &&
              defaults.magic_wand_mode == 0 &&
              !defaults.magic_wand_constrain_to_room &&
              !defaults.magic_wand_visual_similarity &&
              defaults.magic_wand_visual_similarity_threshold == 75 &&
              !defaults.tool_shortcuts_press_to_hold,
          "SelectionSettings defaults mismatch");

  const auto stamp =
      std::chrono::steady_clock::now().time_since_epoch().count();
  const auto tmp_path = std::filesystem::temp_directory_path() /
                        ("tme_selection_settings_" + std::to_string(stamp) +
                         ".toml");

  // Empty config load must yield hover_highlight == true
  {
    ConfigService empty_cfg;
    empty_cfg.setConfigPath(tmp_path);
    SelectionSettings loaded;
    loaded.hover_highlight = false; // prove load overwrites with default true
    SettingsRegistry::loadSelectionSettings(empty_cfg, loaded);
    require(loaded.hover_highlight,
            "missing config key must default hover_highlight to true");
  }

  // Legacy retired visual keys in an older TOML must be silently ignored
  {
    ConfigService legacy_w;
    legacy_w.setConfigPath(tmp_path);
    legacy_w.set("selection.hover_highlight_color", "#FF00FFFF");
    legacy_w.set("selection.hover_highlight_hatch", true);
    legacy_w.set("selection.hover_highlight_hatch_opacity", 40);
    legacy_w.set("selection.hover_highlight_hatch_sync_color", false);
    legacy_w.set("selection.hover_highlight_hatch_color", "#112233FF");
    legacy_w.set("selection.bucket_preview_outline", false);
    legacy_w.set("selection.bucket_preview_color", "#445566FF");
    legacy_w.set("selection.bucket_preview_hatch", false);
    legacy_w.set("selection.bucket_preview_hatch_opacity", 50);
    legacy_w.set("selection.bucket_preview_wash", true);
    legacy_w.set("selection.bucket_preview_wash_opacity", 30);
    require(legacy_w.save(), "legacy TOML save failed");

    ConfigService legacy_r;
    legacy_r.setConfigPath(tmp_path);
    require(legacy_r.load(), "legacy TOML load failed");
    SelectionSettings loaded;
    loaded.hover_highlight = false;
    SettingsRegistry::loadSelectionSettings(legacy_r, loaded);
    require(loaded.hover_highlight && loaded.compensated &&
                loaded.border_is_ground && loaded.magic_wand_mode == 0,
            "legacy retired visual keys must be silently ignored on load");
  }

  // Save custom settings to TOML and reload
  {
    SelectionSettings saved;
    saved.floor_scope = SelectionFloorScope::AllFloors; saved.use_pixel_perfect = true;
    saved.compensated = false; saved.border_is_ground = false;
    saved.merge_move = true; saved.merge_paste = true;
    saved.borderize_drag = false; saved.borderize_drag_threshold = 1234; saved.borderize_paste = false;
    saved.hover_highlight = false; saved.magic_wand_mode = 1;
    saved.magic_wand_constrain_to_room = true;
    saved.magic_wand_visual_similarity = true;
    saved.magic_wand_visual_similarity_threshold = 85;
    saved.tool_shortcuts_press_to_hold = true;

    ConfigService write_cfg;
    write_cfg.setConfigPath(tmp_path);
    SettingsRegistry::saveSelectionSettings(write_cfg, saved);
    require(write_cfg.save(), "ConfigService::save failed");
  }

  {
    ConfigService read_cfg;
    read_cfg.setConfigPath(tmp_path);
    require(read_cfg.load(), "ConfigService::load failed");
    SelectionSettings reloaded;
    SettingsRegistry::loadSelectionSettings(read_cfg, reloaded);
    require(reloaded.floor_scope == SelectionFloorScope::AllFloors &&
                reloaded.use_pixel_perfect == true && reloaded.compensated == false &&
                reloaded.border_is_ground == false && reloaded.merge_move == true &&
                reloaded.merge_paste == true && reloaded.borderize_drag == false &&
                reloaded.borderize_drag_threshold == 1234 && reloaded.borderize_paste == false &&
                reloaded.hover_highlight == false && reloaded.magic_wand_mode == 1 &&
                reloaded.magic_wand_constrain_to_room &&
                reloaded.magic_wand_visual_similarity &&
                reloaded.magic_wand_visual_similarity_threshold == 85 &&
                reloaded.tool_shortcuts_press_to_hold,
            "SelectionSettings TOML round-trip mismatch");
  }

  std::error_code ec;
  std::filesystem::remove(tmp_path, ec);
}

void testAutoBorderGateAndMagicWand() {
  using namespace MapEditor::AppLogic;
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Rendering;
  using MapEditor::Domain::ItemDefinition;
  using MapEditor::Domain::ItemFlag;
  using MapEditor::Domain::Tile;
  using MapEditor::Domain::MagicWandMode;

  BrushRegistry registry;
  MapEditor::Services::ClientDataService client_data;
  std::vector<ItemDefinition> defs;
  auto addDef = [&](uint16_t id, const char *name, ItemGroup grp = ItemGroup::None, bool border = false) {
    ItemDefinition d; d.server_id = id; d.name = name; d.group = grp;
    if (border) { d.flags = d.flags | ItemFlag::AlwaysOnBottom; d.always_on_top_order = 1; }
    defs.push_back(std::move(d));
  };
  addDef(100, "grass", ItemGroup::Ground); addDef(101, "grass", ItemGroup::Ground);
  addDef(200, "grass border", ItemGroup::None, true);
  addDef(300, "stone wall"); addDef(301, "stone wall");
  addDef(400, "Wooden Barrel"); addDef(401, "wooden barrel");
  addDef(500, ""); addDef(501, "");
  client_data.getMutableItemDefinitionStore().setItems(std::move(defs));

  auto gb = std::make_unique<GroundBrush>("Grass", 100, registry);
  gb->addGroundItem(100, 10); gb->addGroundItem(101, 10);
  GroundBrush::BorderRule rule;
  rule.targetNone = true; rule.outer = true; rule.block.addItem(EdgeType::W, 200, 10);
  gb->addBorderRule(rule);
  registry.addBrush(std::move(gb));

  auto wb = std::make_unique<WallBrush>("Stone Wall", 300, registry);
  wb->addWallItem(WallAlign::Horizontal, 300, 10); wb->addWallItem(WallAlign::Vertical, 301, 10);
  registry.addBrush(std::move(wb));

  // Global Auto-Border (A) OFF suppresses paste borderize even when enabled
  {
    auto map = std::make_unique<ChunkedMap>(); map->createNew(32, 32, 1098);
    EditorSession session(std::make_unique<MapInstance>(std::move(map)), 1, &client_data);
    SelectionSettings sel_settings; sel_settings.borderize_paste = true;
    BrushSystem bs; bs.getSettingsService().setAutoBorder(false);
    session.setSelectionSettings(&sel_settings); session.setBrushSystem(&bs);
    std::vector<CopyBuffer::CopiedTile> copied;
    auto pt = std::make_unique<Tile>(Position(0, 0, 0)); pt->setGround(std::make_unique<Item>(100));
    copied.emplace_back(Position(0, 0, 0), std::move(pt));
    session.startPaste(copied, false);
    session.confirmPaste(Position(12, 12, 7), false);
    require(session.getMap()->getTile(Position(12, 12, 7))->hasGround(), "paste must place ground");
    const auto *nb = session.getMap()->getTile(Position(13, 12, 7));
    require(!nb || nb->getItems().empty(), "Auto-Border OFF must suppress paste borderize");
  }

  ChunkedMap map; map.createNew(32, 32, 1098);
  map.getOrCreateTile({5, 5, 7})->setGround(std::make_unique<Item>(100));
  map.getOrCreateTile({6, 5, 7})->setGround(std::make_unique<Item>(101));
  map.getOrCreateTile({7, 5, 7})->addItem(std::make_unique<Item>(200));
  map.getOrCreateTile({5, 10, 7})->addItem(std::make_unique<Item>(300));
  map.getOrCreateTile({6, 10, 7})->addItem(std::make_unique<Item>(301));
  map.getOrCreateTile({10, 10, 7})->addItem(std::make_unique<Item>(400));
  map.getOrCreateTile({11, 10, 7})->addItem(std::make_unique<Item>(401));
  map.getOrCreateTile({10, 12, 7})->addItem(std::make_unique<Item>(500));
  map.getOrCreateTile({11, 12, 7})->addItem(std::make_unique<Item>(501));

  SelectionService sel; SmartSelectionStrategy smart; SelectionPickContext ctx{};
  const MagicWandSelector::ViewportTileBounds vp{0, 0, 20, 20};
  auto run = [&](int x, int y, MagicWandMode m) {
    MagicWandSelector::select(&map, sel, smart, {x, y, 7}, {1, 1}, ctx, m, vp, false, &registry, &client_data);
  };
  run(5, 5, MagicWandMode::Neighbour);
  require(sel.isGroundSelected({5, 5, 7}) && sel.isGroundSelected({6, 5, 7}) && sel.isItemSelected({7, 5, 7}, 0),
          "GroundBrush MagicWand Neighbour must select variants + border ring");
  run(5, 10, MagicWandMode::Neighbour);
  require(sel.isItemSelected({5, 10, 7}, 0) && sel.isItemSelected({6, 10, 7}, 0),
          "WallBrush MagicWand must select connected wall alignments");
  run(10, 10, MagicWandMode::Viewport);
  require(sel.isItemSelected({10, 10, 7}, 0) && sel.isItemSelected({11, 10, 7}, 0),
          "Raw named item MagicWand must match siblings case-insensitively");
  run(10, 12, MagicWandMode::Viewport);
  require(sel.isItemSelected({10, 12, 7}, 0) && !sel.isItemSelected({11, 12, 7}, 0),
          "Unnamed raw item MagicWand must match exact server_id only");
}

void testMergeMoveGroundItemAndSelectionActions() {
  using namespace MapEditor::AppLogic;
  using namespace MapEditor::Brushes;
  using MapEditor::Domain::ItemDefinition;
  using MapEditor::Domain::ItemFlag;
  MapEditor::Services::ClientDataService client_data;
  std::vector<ItemDefinition> defs;
  auto addDef = [&](uint16_t id, uint16_t cid, ItemGroup grp = ItemGroup::None, bool border = false, uint16_t rot = 0) {
    ItemDefinition d; d.server_id = id; d.client_id = cid; d.group = grp; d.rotateTo = rot;
    if (border) { d.flags = d.flags | ItemFlag::AlwaysOnBottom; d.always_on_top_order = 1; }
    defs.push_back(std::move(d));
  };
  addDef(100, 1100, ItemGroup::Ground); addDef(101, 1101, ItemGroup::Ground);
  addDef(200, 1200, ItemGroup::None, true); addDef(400, 1400);
  addDef(600, 1600, ItemGroup::None, false, 601); addDef(601, 1601, ItemGroup::None, false, 600);
  addDef(602, 1602, ItemGroup::None, false, 602); addDef(603, 1603, ItemGroup::None, false, 9999);
  client_data.getMutableItemDefinitionStore().setItems(std::move(defs));
  auto makeItem = [&](uint16_t sid) {
    auto it = std::make_unique<Item>(sid);
    if (const auto *t = client_data.getItemTypeByServerId(sid)) { it->setType(t); it->setClientId(t->client_id); }
    return it;
  };

  // #85-2: ground-typed item in items_ hitting merge_move must keep stack order & no bogus undo
  {
    ChunkedMap map; map.createNew(32, 32, 1098);
    SelectionService sel; HistoryManager hist; MapEditingService ed;
    const Position a{4, 4, 7}, b{5, 4, 7};
    auto *ta = map.getOrCreateTile(a);
    ta->addItemDirect(makeItem(100)); ta->addItemDirect(makeItem(400));
    map.getOrCreateTile(b)->setGround(makeItem(101));
    sel.addEntity(SelectionEntry::forItem(a, 0u, 100u));
    MapEditingService::MoveOptions opts; opts.merge_move = true;
    require(!ed.moveItems(&map, sel, hist, 1, 0, 0, opts), "blocked-only ground-item merge_move must return false");
    require(!hist.canUndo() && ta->getItem(0)->getServerId() == 100 && ta->getItem(1)->getServerId() == 400 &&
            sel.isItemSelected(a, 0), "blocked merge_move must preserve stack order and selection");
    sel.addEntity(SelectionEntry::forItem(a, 1u, 400u)); // [ground(100), prop(400)] -> prop moves, ground stays at 0
    require(ed.moveItems(&map, sel, hist, 1, 0, 0, opts), "partial merge_move must move non-ground item");
    require(ta->getItemCount() == 1 && ta->getItem(0)->getServerId() == 100 && sel.isItemSelected(a, 0) &&
            map.getTile(b)->getItemCount() == 1 && sel.isItemSelected(b, 0), "partial merge_move tracking mismatch");
  }

  // SelectionActions: borderizeSelection, randomizeSelection, rotateSelection
  auto map = std::make_unique<ChunkedMap>(); map->createNew(32, 32, 1098);
  EditorSession session(std::make_unique<MapInstance>(std::move(map)), 1, &client_data);
  BrushSystem bs; bs.getRegistry().setClientDataService(&client_data);
  auto gb = std::make_unique<GroundBrush>("Grass", 100, bs.getRegistry());
  gb->addGroundItem(100, 10); gb->addGroundItem(101, 10);
  GroundBrush::BorderRule rule; rule.targetNone = true; rule.outer = true;
  for (EdgeType e : {EdgeType::N, EdgeType::E, EdgeType::S, EdgeType::W}) rule.block.addItem(e, 200, 10);
  gb->addBorderRule(rule); bs.getRegistry().addBrush(std::move(gb));
  session.setBrushSystem(&bs);
  auto *m = session.getMap(); auto &sel = session.getSelectionService(); auto &hist = session.getHistoryManager();

  const Position rp{14, 10, 7}; auto *rt = m->getOrCreateTile(rp);
  rt->addItemDirect(makeItem(602)); rt->addItemDirect(makeItem(603)); rt->addItemDirect(makeItem(600));
  sel.addEntity(SelectionEntry::forItem(rp, 0u, 602u)); sel.addEntity(SelectionEntry::forItem(rp, 1u, 603u));
  require(SelectionActions::rotateSelection(session) == 0 && !hist.canUndo() &&
          rt->getItem(0)->getServerId() == 602 && rt->getItem(1)->getServerId() == 603,
          "rotateSelection must skip self and unresolved rotateTo without pushing undo");
  sel.clear(); sel.addEntity(SelectionEntry::forItem(rp, 2u, 600u));
  require(SelectionActions::rotateSelection(session) == 1 && rt->getItem(2)->getServerId() == 601 &&
          rt->getItem(2)->getClientId() == 1601 && rt->getItem(2)->getType()->server_id == 601,
          "rotateSelection must update server_id, client_id, and ItemType");
  require(!hist.undo(m, nullptr, &sel).empty() && rt->getItem(2)->getServerId() == 600, "undo rotateSelection failed");

  // Bug #5: 4-item cycle CW/CCW + creature direction CW/CCW + undo
  {
    MapEditor::Services::ClientDataService rot_cd;
    auto mk = [](uint16_t id, uint16_t next) {
      MapEditor::Domain::ItemDefinition d; d.server_id = id; d.client_id = id + 1000;
      d.rotateTo = next; d.flags = MapEditor::Domain::ItemFlag::Rotatable; return d;
    };
    rot_cd.getMutableItemDefinitionStore().setItems({mk(800, 801), mk(801, 802), mk(802, 803), mk(803, 800)});
    auto rmap = std::make_unique<ChunkedMap>(); rmap->createNew(16, 16, 1098);
    EditorSession rsession(std::make_unique<MapInstance>(std::move(rmap)), 2, &rot_cd);
    auto *rm = rsession.getMap(); auto &rsel = rsession.getSelectionService(); auto &rhist = rsession.getHistoryManager();
    const Position cp{6, 6, 7}; auto *ct = rm->getOrCreateTile(cp);
    auto chair = std::make_unique<Item>(800); chair->setType(rot_cd.getItemTypeByServerId(800)); chair->setClientId(1800);
    ct->addItemDirect(std::move(chair)); ct->setCreature(std::make_unique<Creature>("Orc", 60, 2, false));
    rsel.addEntity(SelectionEntry::forItem(cp, 0u, 800u)); rsel.addEntity(SelectionEntry::forCreature(cp));
    require(SelectionActions::rotateSelection(rsession, true) == 2 && ct->getItem(0)->getServerId() == 801 && ct->getCreature()->direction == 3, "CW 800->801, dir 2->3 failed");
    require(SelectionActions::rotateSelection(rsession, true) == 2 && ct->getItem(0)->getServerId() == 802 && ct->getCreature()->direction == 0, "CW 801->802, dir 3->0 failed");
    require(SelectionActions::rotateSelection(rsession, false) == 2 && ct->getItem(0)->getServerId() == 801 && ct->getCreature()->direction == 3, "CCW 802->801, dir 0->3 failed");
    require(SelectionActions::rotateSelection(rsession, false) == 2 && ct->getItem(0)->getServerId() == 800 && ct->getCreature()->direction == 2, "CCW 801->800, dir 3->2 failed");
    require(SelectionActions::rotateSelection(rsession, false) == 2 && ct->getItem(0)->getServerId() == 803 && ct->getCreature()->direction == 1, "CCW 800->803, dir 2->1 failed");
    require(!rhist.undo(rm, nullptr, &rsel).empty() && ct->getItem(0)->getServerId() == 800 && ct->getCreature()->direction == 2, "undo CCW failed");
  }

  const Position gp{9, 10, 7}, bp{10, 10, 7};
  m->getOrCreateTile(gp)->setGround(makeItem(100));
  m->getOrCreateTile(bp)->addItemDirect(makeItem(400));
  sel.clear(); sel.addEntity(SelectionEntry::forGround(gp, 100u)); sel.addEntity(SelectionEntry::forItem(bp, 0u, 400u));
  require(SelectionActions::borderizeSelection(session, &bs) > 0, "borderizeSelection should mutate border");
  require(m->getTile(bp)->getItemCount() == 2 && m->getTile(bp)->getItem(0)->getServerId() == 200 &&
          sel.isItemSelected(bp, 1) && !sel.isItemSelected(bp, 0), "borderizeSelection must shift selected item to 1");
  require(!hist.undo(m, nullptr, &sel).empty() && m->getTile(bp)->getItemCount() == 1 && sel.isItemSelected(bp, 0),
          "undo borderizeSelection failed");

  sel.clear(); m->getOrCreateTile(gp)->addItemDirect(makeItem(400)); sel.addEntity(SelectionEntry::forItem(gp, 0u, 400u));
  require(SelectionActions::randomizeSelection(session, &bs) == 0, "randomizeSelection must ignore unselected ground");
  sel.addEntity(SelectionEntry::forGround(gp, 100u));
  size_t rand_hits = 0;
  for (int i = 0; i < 32 && rand_hits == 0; ++i) rand_hits = SelectionActions::randomizeSelection(session, &bs);
  require(rand_hits == 1 && m->getTile(gp)->getGround()->getServerId() == 101, "randomizeSelection failed on selected ground");
}

void testClipboardRawGroundAndBrushIdTransfer() {
  MapEditor::Services::ClientDataService cd;
  MapEditor::Domain::ItemDefinition gDef;
  gDef.server_id = 100;
  gDef.client_id = 100;
  gDef.group = ItemGroup::Ground;
  cd.getMutableItemDefinitionStore().setItems({gDef});

  auto mapPtr = std::make_unique<ChunkedMap>();
  mapPtr->createNew(16, 16, 1098);
  const Position srcPos{2, 2, 7};
  const Position dstPos{6, 6, 7};
  auto *src = mapPtr->getOrCreateTile(srcPos);
  src->emplaceGround(100, cd.getItemTypeByServerId(100));
  src->setGroundBrushId(MapEditor::Brushes::InvalidBrushId);
  src->setSpawn(std::make_unique<Spawn>(srcPos, 2));
  src->setSpawnBrushId(42u);
  src->setCreature(std::make_unique<Creature>("Rat", 60, 2, false));
  src->setCreatureBrushId(99u);

  // Pre-stamp destination with a non-invalid ground_brush_id so pasting RAW
  // ground proves it actively overwrites 77u -> InvalidBrushId (not default state).
  auto *preDst = mapPtr->getOrCreateTile(dstPos);
  preDst->emplaceGround(100, cd.getItemTypeByServerId(100));
  preDst->setGroundBrushId(77u);

  MapEditor::AppLogic::MapTabManager clipTabs;
  clipTabs.setClientData(&cd);
  clipTabs.openMap(std::move(mapPtr), {});
  auto &session = *clipTabs.getActiveSession();
  session.getSelectionService().addEntity(SelectionEntry::forGround(srcPos, 100u));
  session.getSelectionService().addEntity(SelectionEntry::forCreature(srcPos));
  session.getSelectionService().addEntity(SelectionEntry::forSpawn(srcPos));

  CopyBuffer buf;
  ClipboardService clip(buf);
  clip.copy(session);
  session.startPaste(buf.getTiles(), false);
  session.confirmPaste(dstPos, false);

  const auto *dst = session.getMap()->getTile(dstPos);
  require(dst && dst->hasGround() &&
              dst->getGroundBrushId() == MapEditor::Brushes::InvalidBrushId &&
              dst->getCreatureBrushId() == 99u &&
              dst->getSpawnBrushId() == 42u,
          "Clipboard Copy/Paste must overwrite dst ground_brush_id=77u with RAW InvalidBrushId and transfer creature/spawn brush IDs");

  auto &hist = session.getHistoryManager();
  require(!hist.undo(session.getMap(), nullptr).empty(),
          "Undo clipboard RAW paste failed");
  dst = session.getMap()->getTile(dstPos);
  require(dst && dst->getGroundBrushId() == 77u && !dst->hasCreature() &&
              !dst->hasSpawn(),
          "Undo clipboard RAW paste must restore pre-stamped ground_brush_id=77u");

  require(!hist.redo(session.getMap(), nullptr).empty(),
          "Redo clipboard RAW paste failed");
  dst = session.getMap()->getTile(dstPos);
  require(dst && dst->hasGround() &&
              dst->getGroundBrushId() == MapEditor::Brushes::InvalidBrushId &&
              dst->getCreatureBrushId() == 99u &&
              dst->getSpawnBrushId() == 42u,
          "Redo clipboard RAW paste must restore RAW InvalidBrushId and creature/spawn brush IDs");
}

void testRandomizeSelectionPreservesGroundEquivalentAndVoidBorders() {
  using namespace MapEditor::AppLogic;
  using namespace MapEditor::Brushes;
  using MapEditor::Domain::ItemDefinition;
  using MapEditor::Domain::ItemGroup;
  using MapEditor::Services::Selection::SelectionActions;

  MapEditor::Services::ClientDataService cd;
  std::vector<ItemDefinition> defs;
  auto addGround = [&](uint16_t sid) {
    ItemDefinition d;
    d.server_id = sid;
    d.client_id = sid;
    d.group = ItemGroup::Ground;
    defs.push_back(std::move(d));
  };
  addGround(3152); // Banuta variant 1
  addGround(3153); // Banuta variant 2
  addGround(3154); // Banuta variant 3
  addGround(3160); // Banuta ground_equivalent border -> 3152
  addGround(3139); // Dark wooden floor base
  addGround(3140); // Dark wooden floor standalone void border (N)
  addGround(3141); // Dark wooden floor standalone void border (S)
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));

  auto map = std::make_unique<ChunkedMap>();
  map->createNew(32, 32, 760);
  EditorSession session(std::make_unique<MapInstance>(std::move(map)), 1, &cd);
  BrushSystem bs;
  auto &reg = bs.getRegistry();
  reg.setClientDataService(&cd);

  auto banuta = std::make_unique<GroundBrush>("banuta floor", 3152, reg);
  banuta->addGroundItem(3152, 10);
  banuta->addGroundItem(3153, 10);
  banuta->addGroundItem(3154, 10);
  BorderBlock geBlk;
  geBlk.setTemplateId(23);
  geBlk.setGroundEquivalent(3152);
  geBlk.addItem(EdgeType::N, 3160, 1);
  reg.registerBorderTemplate(23, geBlk);
  banuta->addBorderRule({.block = geBlk, .outer = false});
  reg.addBrush(std::move(banuta));

  auto darkWood = std::make_unique<GroundBrush>("dark wooden floor", 3139, reg);
  darkWood->addGroundItem(3139, 10);
  BorderBlock voidBlk;
  voidBlk.setTemplateId(22);
  voidBlk.addItem(EdgeType::N, 3140, 1);
  voidBlk.addItem(EdgeType::S, 3141, 1);
  reg.registerBorderTemplate(22, voidBlk);
  darkWood->addBorderRule({.block = voidBlk, .outer = true, .targetNone = true});
  reg.addBrush(std::move(darkWood));
  reg.bindBorderMetadataToStore(cd.getMutableItemDefinitionStore());
  session.setBrushSystem(&bs);

  auto makeGround = [&](uint16_t sid) {
    auto it = std::make_unique<Item>(sid);
    if (const auto *t = cd.getItemTypeByServerId(sid)) {
      it->setType(t);
      it->setClientId(t->client_id);
    }
    return it;
  };

  auto *m = session.getMap();
  auto &sel = session.getSelectionService();
  auto &hist = session.getHistoryManager();

  const Position pBorder{10, 10, 7};
  const Position pVoid{11, 10, 7};
  m->getOrCreateTile(pBorder)->setGround(makeGround(3160));
  m->getOrCreateTile(pVoid)->setGround(makeGround(3140));
  sel.addEntity(SelectionEntry::forGround(pBorder, 3160u));
  sel.addEntity(SelectionEntry::forGround(pVoid, 3140u));

  // Only ground_equivalent (3160) and standalone void border (3140) selected -> 0 mutations.
  require(SelectionActions::randomizeSelection(session, session, &bs) == 0u,
          "randomizeSelection must not overwrite ground_equivalent or standalone void borders");
  require(m->getTile(pBorder)->getGround()->getServerId() == 3160u &&
              m->getTile(pVoid)->getGround()->getServerId() == 3140u,
          "Border tiles must keep their exact server IDs");

  // Add base Banuta ground tiles: base tiles randomize while 3160 and 3140 stay untouched.
  for (int x = 12; x <= 19; ++x) {
    const Position p{x, 10, 7};
    m->getOrCreateTile(p)->setGround(makeGround(3152));
    sel.addEntity(SelectionEntry::forGround(p, 3152u));
  }
  const size_t randomized = SelectionActions::randomizeSelection(session, session, &bs);
  require(randomized > 0u, "Base Banuta tiles must still randomize");
  require(m->getTile(pBorder)->getGround()->getServerId() == 3160u &&
              m->getTile(pVoid)->getGround()->getServerId() == 3140u,
          "Mixed randomizeSelection must preserve 3160 and 3140 while randomizing base tiles");

  // Undo & redo must restore/reapply randomized base tiles while keeping 3160/3140 intact.
  const auto *itemStore = &cd.getItemDefinitionStore();
  require(!hist.undo(m, itemStore, &sel).empty(), "Undo randomizeSelection failed");
  for (int x = 12; x <= 19; ++x) {
    require(m->getTile({x, 10, 7})->getGround()->getServerId() == 3152u,
            "Undo randomizeSelection must restore base tiles to 3152");
  }
  require(!hist.redo(m, itemStore, &sel).empty(), "Redo randomizeSelection failed");
  require(m->getTile(pBorder)->getGround()->getServerId() == 3160u &&
              m->getTile(pVoid)->getGround()->getServerId() == 3140u,
          "Redo randomizeSelection must keep 3160 and 3140 untouched");

  // SelectionActions::borderizeTiles must also re-borderize a standalone void border in ground_.
  m->getOrCreateTile({20, 20, 7})->setGround(makeGround(3139));
  m->getOrCreateTile({20, 19, 7})->setGround(makeGround(3140)); // wrong edge (N instead of S)
  const std::array<Position, 1> bpos{{{20, 19, 7}}};
  SelectionActions::borderizeTiles(*m, bs, bpos);
  require(m->getTile({20, 19, 7})->getGround()->getServerId() == 3141u,
          "borderizeTiles must heal wrong-edge standalone void border stored in ground_");
}

} // namespace

#include "SelectionMetadataTransferTests.h"

TME_TEST_MAIN(SelectionEditRoundTripTests) {
  try {
    testZeroUafAcrossSelectMutateUndoRedoDelete();
    testMoveGroundMultiItemOrderDzMergeAndUndoRedo();
    testClipboardCutCopyPasteAndMergePaste();
    testDragPreviewNoDoubleStacking();
    testSelectionSettingsTomlRoundTrip();
    testAutoBorderGateAndMagicWand();
    testMergeMoveGroundItemAndSelectionActions();
    testTileFlagsAndZoneIdsTransfer();
    testBorderSelectionIsolationAndDragParity();
    testClipboardRawGroundAndBrushIdTransfer();
    testRandomizeSelectionPreservesGroundEquivalentAndVoidBorders();
    std::cout << "SelectionEditRoundTripTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "SelectionEditRoundTripTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
