#include "Rendering/Selection/MagicWandSelector.h"
#include "Rendering/Selection/MagicWandVisualMatcher.h"
#include "Rendering/Selection/SmartSelectionStrategy.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Tile.h"
#include "IO/ISpriteSource.h"
#include "MagicWandVisualTestHelpers.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Sprites/SpriteVisualSignatureCache.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/SettingsRegistry.h"
#include "Tests/TestEntry.h"
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Tests;
using Rendering::MagicWandPreviewCache;
using Rendering::MagicWandSelector;
using Rendering::SelectionPickContext;
using Rendering::SmartSelectionStrategy;
using Brushes::BrushRegistry;
using Brushes::WallAlign;
using Brushes::WallBrush;
using Brushes::WallDecorationBrush;
using Domain::ChunkedMap;
using Domain::Item;
using Domain::ItemDefinition;
using Domain::ItemFlag;
using Domain::ItemGroup;
using Domain::ItemTypeEnum;
using Domain::MagicWandMode;
using Domain::SelectionSettings;
using Rendering::SpriteVisualSignature;
using Services::ClientDataService;
using Services::ConfigService;
using Services::SettingsRegistry;
using Services::SpriteManager;
using Services::Selection::SelectionService;

void require(bool cond, const char *msg) {
  if (!cond) throw std::runtime_error(msg);
}

void testSignatureOrientationShapeAndMaterialSeparation() {
  const auto brick_h = SpriteVisualSignature::computeFromRgba(32, 32, makeBrickRgba(false));
  const auto brick_v = SpriteVisualSignature::computeFromRgba(32, 32, makeBrickRgba(true));
  const auto brick_mud = SpriteVisualSignature::computeFromRgba(32, 32, makeBrickRgba(false, 0.30f));
  const auto brick_win = SpriteVisualSignature::computeFromRgba(32, 32, makeBrickRgba(false, 0.0f, true));
  const auto stone_full = SpriteVisualSignature::computeFromRgba(32, 32, makeGrayStoneRgba(0));
  const auto stone_rail = SpriteVisualSignature::computeFromRgba(32, 32, makeGrayStoneRgba(16));
  const auto plaster = SpriteVisualSignature::computeFromRgba(32, 32, makeSolidNoiseRgba({225, 224, 218}, 2));
  const auto wood = SpriteVisualSignature::computeFromRgba(32, 32, makeWoodWallRgba());
  const auto red_box = SpriteVisualSignature::computeFromRgba(32, 32, makeOutlinedSolid({210, 40, 40}));
  const auto blue_box = SpriteVisualSignature::computeFromRgba(32, 32, makeOutlinedSolid({40, 70, 220}));

  const float sim_hv = SpriteVisualSignature::computeSimilarity(brick_h, brick_v);
  const float sim_rail = SpriteVisualSignature::computeSimilarity(stone_full, stone_rail);
  const float sim_mud = SpriteVisualSignature::computeSimilarity(brick_h, brick_mud);
  const float sim_win = SpriteVisualSignature::computeSimilarity(brick_h, brick_win);
  const float sim_bs = SpriteVisualSignature::computeSimilarity(brick_h, stone_full);
  const float sim_bp = SpriteVisualSignature::computeSimilarity(brick_h, plaster);
  const float sim_bw = SpriteVisualSignature::computeSimilarity(brick_h, wood);
  const float sim_rb = SpriteVisualSignature::computeSimilarity(red_box, blue_box);

  require(sim_hv > 0.90f && sim_rail > 0.90f, "hv and stone railing must exceed 0.90");
  require(sim_mud >= 0.78f && sim_win >= 0.75f, "muddy brick (>=0.78) and window (>=0.75) must match");
  require(sim_bs < 0.45f && sim_bp < 0.35f, "brick vs stone (<0.45) and plaster (<0.35) must separate");
  require(sim_bw < 0.55f && sim_rb < 0.35f, "brick vs wood (<0.55) and red vs blue (<0.35) must separate");
}

void testVenoreHouseSymmetricMatchingAndCategoryGate() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->addRgba(101, 32, 32, makeBrickRgba(false)); src->addRgba(102, 32, 32, makeBrickRgba(true));
  src->addRgba(103, 32, 32, makeBrickRgba(false, 0.30f)); src->addRgba(104, 32, 32, makeBrickRgba(false, 0.0f, true));
  src->addRgba(105, 32, 32, makeWoodWallRgba()); src->addRgba(106, 32, 32, makeGrayStoneRgba(0));
  src->addRgba(107, 32, 32, makeSolidNoiseRgba({78, 128, 46}, 6));
  SpriteManager sm(src, true);

  auto makeDef = [](uint16_t id, const char *name, uint32_t sp, ItemGroup grp, ItemFlag fl,
                    int8_t top = 0, ItemTypeEnum it = ItemTypeEnum::None, bool fc = false) {
    ItemDefinition d; d.server_id = id; d.client_id = id; d.name = name; d.group = grp;
    d.flags = fl; d.always_on_top_order = top; d.item_type = it; d.floor_change = fc;
    d.sprite_ids.push_back(sp); return d;
  };
  const ItemFlag kWallFlags = ItemFlag::Unpassable | ItemFlag::BlockMissiles | ItemFlag::AlwaysOnBottom;
  const ItemFlag kWinFlags = ItemFlag::Unpassable | ItemFlag::AlwaysOnBottom;
  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeDef(19485, "brick wall", 101, ItemGroup::None, kWallFlags, 2),
      makeDef(19481, "brick wall", 102, ItemGroup::None, kWallFlags, 2),
      makeDef(19980, "closed door", 105, ItemGroup::None, ItemFlag::Unpassable, 0, ItemTypeEnum::Door),
      makeDef(19483, "muddy brick wall", 103, ItemGroup::None, kWallFlags, 2),
      makeDef(19810, "small window", 104, ItemGroup::None, kWinFlags, 2),
      makeDef(1050, "stone wall", 106, ItemGroup::None, kWallFlags, 2),
      makeDef(4526, "grass", 107, ItemGroup::Ground, ItemFlag::FullTile),
      makeDef(1754, "bed", 101, ItemGroup::None, ItemFlag::Unpassable, 0, ItemTypeEnum::Bed),
      makeDef(1770, "barrel", 101, ItemGroup::Container, ItemFlag::Unpassable | ItemFlag::Moveable, 0, ItemTypeEnum::Container),
      makeDef(19510, "ladder", 101, ItemGroup::None, ItemFlag::Unpassable, 0, ItemTypeEnum::None, true),
      makeDef(1933, "mossy wall", 101, ItemGroup::None, kWallFlags, 2),
  });
  BrushRegistry registry;
  auto venore = std::make_unique<WallBrush>("venore brick wall", 19485, registry);
  venore->addWallItem(WallAlign::Horizontal, 19485, 10); venore->addWallItem(WallAlign::Vertical, 19481, 10);
  Brushes::DoorNode door; door.type = Brushes::DoorType::Normal; door.items = {19980};
  venore->addDoorItem(WallAlign::Horizontal, door); registry.addBrush(std::move(venore));
  auto stone = std::make_unique<WallBrush>("stone wall", 1050, registry);
  stone->addWallItem(WallAlign::Horizontal, 1050, 10); registry.addBrush(std::move(stone));
  auto deco = std::make_unique<WallDecorationBrush>("mossy wall", 1933, registry);
  deco->addWallItem(WallAlign::Horizontal, 1933, 10); registry.addBrush(std::move(deco));

  ChunkedMap map; map.createNew(32, 32, 1098);
  auto put = [&](int32_t x, int32_t y, uint16_t id, bool g = false) {
    auto *t = map.getOrCreateTile({x, y, 7});
    if (g) t->setGround(makeTyped(id, cd.getItemTypeByServerId(id)));
    else t->addItem(makeTyped(id, cd.getItemTypeByServerId(id)));
  };
  put(5, 5, 19485); put(6, 5, 19481); put(7, 5, 19980); put(8, 5, 19483); put(9, 5, 19810);
  put(10, 5, 1050); put(5, 6, 4526, true); put(6, 6, 1754); put(7, 6, 1770); put(8, 6, 19510); put(9, 6, 1933);

  SelectionSettings ss; ss.magic_wand_visual_similarity = false; ss.magic_wand_visual_similarity_threshold = 75;
  SelectionPickContext ctx{}; ctx.selection_settings = &ss; ctx.sprite_manager = &sm; ctx.current_floor = 7;
  SmartSelectionStrategy smart(&cd); SelectionService sel; const MagicWandSelector::ViewportTileBounds vp{0, 0, 20, 20};

  MagicWandSelector::select(&map, sel, smart, {5, 5, 7}, {16, 16}, ctx, MagicWandMode::Neighbour, vp, false, &registry, &cd);
  require(sel.size() == 3u && !sel.isItemSelected({8, 5, 7}, 0), "default OFF must not match RAW muddy brick wall");

  ss.magic_wand_visual_similarity = true;
  for (MagicWandMode mode : {MagicWandMode::Neighbour, MagicWandMode::Viewport}) {
    for (int32_t seed_x : {5, 8}) {
      MagicWandSelector::select(&map, sel, smart, {seed_x, 5, 7}, {16, 16}, ctx, mode, vp, false, &registry, &cd);
      require(sel.isItemSelected({5, 5, 7}, 0) && sel.isItemSelected({6, 5, 7}, 0) &&
                  sel.isItemSelected({7, 5, 7}, 0) && sel.isItemSelected({8, 5, 7}, 0) &&
                  sel.isItemSelected({9, 5, 7}, 0) && sel.size() == 5u,
              "ON (75%) must symmetrically select venore brick wall, door, muddy wall, and muddy window");
      require(!sel.isItemSelected({10, 5, 7}, 0) && !sel.isGroundSelected({5, 6, 7}) &&
                  !sel.isItemSelected({6, 6, 7}, 0) && !sel.isItemSelected({7, 6, 7}, 0) &&
                  !sel.isItemSelected({8, 6, 7}, 0) && !sel.isItemSelected({9, 6, 7}, 0),
              "category gate must exclude gray stone wall, grass, bed, barrel, ladder, and decoration");
    }
  }
  ss.magic_wand_visual_similarity_threshold = 95;
  MagicWandSelector::select(&map, sel, smart, {5, 5, 7}, {16, 16}, ctx, MagicWandMode::Viewport, vp, false, &registry, &cd);
  require(!sel.isItemSelected({8, 5, 7}, 0) && !sel.isItemSelected({9, 5, 7}, 0),
          "95% threshold must separate muddy variants from clean venore brick wall");
}

void testCastleStoneWallAndRailingNoGroundLeak() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->addRgba(201, 32, 32, makeGrayStoneRgba(0));
  src->addRgba(202, 32, 32, makeGrayStoneRgba(16));
  src->addRgba(203, 32, 32, makeGrayStoneRgba(0));
  SpriteManager sm(src, true);

  ItemDefinition wall_def, rail_def, floor_def;
  wall_def.server_id = 1050; wall_def.client_id = 1050; wall_def.name = "stone wall";
  wall_def.flags = ItemFlag::Unpassable | ItemFlag::BlockMissiles | ItemFlag::AlwaysOnBottom;
  wall_def.always_on_top_order = 2; wall_def.sprite_ids = {201};
  rail_def.server_id = 1524; rail_def.client_id = 1524; rail_def.name = "stone railing";
  rail_def.flags = ItemFlag::Unpassable; rail_def.sprite_ids = {202};
  floor_def.server_id = 406; floor_def.client_id = 406; floor_def.name = "stone tile";
  floor_def.group = ItemGroup::Ground; floor_def.flags = ItemFlag::FullTile; floor_def.sprite_ids = {203};

  ClientDataService cd; cd.getMutableItemDefinitionStore().setItems({wall_def, rail_def, floor_def});
  BrushRegistry registry;
  auto stone = std::make_unique<WallBrush>("stone wall", 1050, registry);
  stone->addWallItem(WallAlign::Horizontal, 1050, 10); registry.addBrush(std::move(stone));

  ChunkedMap map; map.createNew(32, 32, 1098);
  auto *t1 = map.getOrCreateTile({5, 5, 7}); t1->setGround(makeTyped(406, cd.getItemTypeByServerId(406)));
  t1->addItem(makeTyped(1050, cd.getItemTypeByServerId(1050)));
  auto *t2 = map.getOrCreateTile({6, 5, 7}); t2->setGround(makeTyped(406, cd.getItemTypeByServerId(406)));
  t2->addItem(makeTyped(1524, cd.getItemTypeByServerId(1524)));
  map.getOrCreateTile({6, 6, 7})->setGround(makeTyped(406, cd.getItemTypeByServerId(406)));

  SelectionSettings ss; ss.magic_wand_visual_similarity = true; ss.magic_wand_visual_similarity_threshold = 75;
  SelectionPickContext ctx{}; ctx.selection_settings = &ss; ctx.sprite_manager = &sm; ctx.current_floor = 7;
  SmartSelectionStrategy smart(&cd); SelectionService sel;
  const MagicWandSelector::ViewportTileBounds vp{0, 0, 20, 20};
  for (MagicWandMode mode : {MagicWandMode::Neighbour, MagicWandMode::Viewport}) {
    MagicWandSelector::select(&map, sel, smart, {5, 5, 7}, {16, 16}, ctx, mode, vp, false, &registry, &cd);
    require(sel.size() == 2u && sel.isItemSelected({5, 5, 7}, 0) && sel.isItemSelected({6, 5, 7}, 0),
            "stone wall must match RAW stone railing");
    require(!sel.isGroundSelected({5, 5, 7}) && !sel.isGroundSelected({6, 5, 7}) && !sel.isGroundSelected({6, 6, 7}),
            "stone wall must never leak to identical-gray stone ground");
  }
}

void testRockWallAndMountainCliffMatching() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  for (uint32_t sp = 601; sp <= 606; ++sp) src->addRgba(sp, 32, 32, makeGrayStoneRgba(0));
  SpriteManager sm(src, true);
  auto mk = [](uint16_t id, const char *n, uint32_t sp, ItemGroup g, ItemFlag f, int8_t top) {
    ItemDefinition d; d.server_id = id; d.client_id = id; d.name = n; d.group = g; d.flags = f;
    d.always_on_top_order = top; d.sprite_ids = {sp}; return d;
  };
  const ItemFlag kWallF = ItemFlag::Unpassable | ItemFlag::BlockMissiles | ItemFlag::AlwaysOnBottom;
  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      mk(904, "rock wall", 601, ItemGroup::None, kWallF, 2),
      mk(875, "mountain cliff", 602, ItemGroup::None, kWallF, 2),
      mk(873, "mountain", 603, ItemGroup::None, kWallF, 2),
      mk(919, "mountain", 604, ItemGroup::Ground, ItemFlag::FullTile, 0),
      mk(4544, "grass border", 605, ItemGroup::None, ItemFlag::AlwaysOnBottom, 1),
      mk(914, "stone archway", 606, ItemGroup::None, ItemFlag::AlwaysOnBottom, 1),
  });
  BrushRegistry registry;
  auto rw = std::make_unique<WallBrush>("rock wall", 904, registry);
  rw->addWallItem(WallAlign::Horizontal, 904, 10); registry.addBrush(std::move(rw));
  auto mtn = std::make_unique<Brushes::GroundBrush>("mountain", 919, registry);
  mtn->addGroundItem(919, 10);
  Brushes::GroundBrush::BorderRule rule; rule.targetNone = true; rule.outer = true;
  rule.block.addItem(Brushes::EdgeType::E, 873, 10); mtn->addBorderRule(rule);
  registry.addBrush(std::move(mtn));
  {
    Brushes::BorderBlock b1;
    b1.setGroup(1);
    b1.addItem(Brushes::EdgeType::S, 875, 1);
    b1.addItem(Brushes::EdgeType::E, 873, 1);
    registry.registerBorderBlockMetadata(b1);
    Brushes::BorderBlock b2;
    b2.setGroup(2);
    b2.addItem(Brushes::EdgeType::S, 4544, 1);
    registry.registerBorderBlockMetadata(b2);
  }
  ChunkedMap map; map.createNew(16, 16, 1098);
  map.getOrCreateTile({4, 5, 7})->addItem(makeTyped(914, cd.getItemTypeByServerId(914)));
  map.getOrCreateTile({5, 5, 7})->addItem(makeTyped(904, cd.getItemTypeByServerId(904)));
  map.getOrCreateTile({6, 5, 7})->addItem(makeTyped(875, cd.getItemTypeByServerId(875)));
  map.getOrCreateTile({7, 5, 7})->addItem(makeTyped(873, cd.getItemTypeByServerId(873)));
  map.getOrCreateTile({8, 5, 7})->setGround(makeTyped(919, cd.getItemTypeByServerId(919)));
  map.getOrCreateTile({6, 6, 7})->addItem(makeTyped(4544, cd.getItemTypeByServerId(4544)));
  SelectionSettings ss; ss.magic_wand_visual_similarity = true; ss.magic_wand_visual_similarity_threshold = 75;
  SelectionPickContext ctx{}; ctx.selection_settings = &ss; ctx.sprite_manager = &sm; ctx.current_floor = 7;
  SmartSelectionStrategy smart(&cd); SelectionService sel; const MagicWandSelector::ViewportTileBounds vp{0, 0, 12, 12};
  for (MagicWandMode mode : {MagicWandMode::Neighbour, MagicWandMode::Viewport}) {
    for (int32_t sx : {5, 6, 4}) {
      MagicWandSelector::select(&map, sel, smart, {sx, 5, 7}, {16, 16}, ctx, mode, vp, false, &registry, &cd);
      require(sel.size() == 4u && sel.isItemSelected({4, 5, 7}, 0) && sel.isItemSelected({5, 5, 7}, 0) &&
                  sel.isItemSelected({6, 5, 7}, 0) && sel.isItemSelected({7, 5, 7}, 0),
              "rock wall, RAW cliff 875, mountain cliff 873, and stone archway 914 must match symmetrically");
    }
    MagicWandSelector::select(&map, sel, smart, {7, 5, 7}, {16, 16}, ctx, mode, vp, false, &registry, &cd);
    require(sel.isItemSelected({4, 5, 7}, 0) && sel.isItemSelected({5, 5, 7}, 0) &&
                sel.isItemSelected({6, 5, 7}, 0) && sel.isItemSelected({7, 5, 7}, 0) && !sel.isItemSelected({6, 6, 7}, 0),
            "GroundBrush cliff 873 must match archway, rock wall, and RAW cliff, excluding flat border 4544");
  }
}

void testPreviewCacheInvalidationAndSettingsTomlRoundTrip() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->addRgba(301, 32, 32, makeBrickRgba(false));
  src->addRgba(302, 32, 32, makeBrickRgba(false, 0.30f));
  SpriteManager sm(src, true);

  ItemDefinition d1, d2;
  d1.server_id = 19485; d1.client_id = 19485; d1.name = "brick wall";
  d1.flags = ItemFlag::Unpassable | ItemFlag::BlockMissiles | ItemFlag::AlwaysOnBottom;
  d1.always_on_top_order = 2; d1.sprite_ids = {301};
  d2.server_id = 19483; d2.client_id = 19483; d2.name = "muddy brick wall";
  d2.flags = ItemFlag::Unpassable | ItemFlag::BlockMissiles | ItemFlag::AlwaysOnBottom;
  d2.always_on_top_order = 2; d2.sprite_ids = {302};
  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({d1, d2});
  BrushRegistry registry;
  auto venore = std::make_unique<WallBrush>("venore brick wall", 19485, registry);
  venore->addWallItem(WallAlign::Horizontal, 19485, 10);
  registry.addBrush(std::move(venore));

  ChunkedMap map; map.createNew(16, 16, 1098);
  map.getOrCreateTile({5, 5, 7})->addItem(makeTyped(19485, cd.getItemTypeByServerId(19485)));
  map.getOrCreateTile({6, 5, 7})->addItem(makeTyped(19483, cd.getItemTypeByServerId(19483)));

  SelectionSettings ss;
  SelectionPickContext ctx{}; ctx.selection_settings = &ss; ctx.sprite_manager = &sm; ctx.current_floor = 7;
  SmartSelectionStrategy smart(&cd);
  MagicWandPreviewCache cache;
  const MagicWandSelector::ViewportTileBounds vp{0, 0, 12, 12};

  MagicWandSelector::computePreview(&map, smart, {5, 5, 7}, {16, 16}, ctx,
                                    MagicWandMode::Neighbour, vp, false, &registry, &cd, false, cache);
  const uint64_t rev1 = cache.preview.revision;
  require(cache.preview.entries.size() == 1u, "OFF preview must match 1 tile");

  ss.magic_wand_visual_similarity = true;
  ss.magic_wand_visual_similarity_threshold = 75;
  MagicWandSelector::computePreview(&map, smart, {5, 5, 7}, {16, 16}, ctx,
                                    MagicWandMode::Neighbour, vp, false, &registry, &cd, false, cache);
  const uint64_t rev2 = cache.preview.revision;
  require(rev2 > rev1 && cache.preview.entries.size() == 2u,
          "enabling visual similarity must invalidate preview cache and match 2 tiles");

  ss.magic_wand_visual_similarity_threshold = 95;
  MagicWandSelector::computePreview(&map, smart, {5, 5, 7}, {16, 16}, ctx,
                                    MagicWandMode::Neighbour, vp, false, &registry, &cd, false, cache);
  require(cache.preview.revision > rev2 && cache.preview.entries.size() == 1u,
          "changing threshold must invalidate preview cache and narrow back to 1 tile");

  // TOML defaults, round-trip, and clamping.
  const auto uniq = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto tmp = std::filesystem::temp_directory_path() /
                   ("tme_visual_sim_test_" + std::to_string(uniq) + ".toml");
  std::error_code ec;
  std::filesystem::remove(tmp, ec);
  {
    ConfigService cfg; cfg.setConfigPath(tmp); SelectionSettings loaded;
    SettingsRegistry::loadSelectionSettings(cfg, loaded);
    require(!loaded.magic_wand_visual_similarity && loaded.magic_wand_visual_similarity_threshold == 75,
            "SettingsRegistry defaults must be OFF / 75");
    loaded.magic_wand_visual_similarity = true; loaded.magic_wand_visual_similarity_threshold = 82;
    SettingsRegistry::saveSelectionSettings(cfg, loaded);
    require(cfg.save(), "ConfigService save must succeed");
  }
  {
    ConfigService cfg; cfg.setConfigPath(tmp); require(cfg.load(), "ConfigService load must succeed");
    SelectionSettings loaded; SettingsRegistry::loadSelectionSettings(cfg, loaded);
    require(loaded.magic_wand_visual_similarity && loaded.magic_wand_visual_similarity_threshold == 82,
            "SettingsRegistry must round-trip visual similarity settings");
    cfg.set("selection.magic_wand_visual_similarity_threshold", 10);
    SettingsRegistry::loadSelectionSettings(cfg, loaded);
    require(loaded.magic_wand_visual_similarity_threshold == 50, "threshold must clamp low to 50");
    cfg.set("selection.magic_wand_visual_similarity_threshold", 100);
    SettingsRegistry::loadSelectionSettings(cfg, loaded);
    require(loaded.magic_wand_visual_similarity_threshold == 95, "threshold must clamp high to 95");
  }
  std::filesystem::remove(tmp, ec);
}

void testMultiSpriteCacheRehashSafety() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  for (uint32_t id = 500; id < 532; ++id) src->addRgba(id, 32, 32, makeBrickRgba((id & 1u) != 0));
  SpriteManager sm(src, true);

  auto make4x4 = [](uint16_t sid, uint32_t base_sp) {
    ItemDefinition d; d.server_id = sid; d.client_id = sid; d.name = "big wall";
    d.width = 4; d.height = 4; d.flags = ItemFlag::Unpassable | ItemFlag::BlockMissiles | ItemFlag::AlwaysOnBottom;
    d.always_on_top_order = 2;
    for (uint32_t i = 0; i < 16; ++i) d.sprite_ids.push_back(base_sp + i);
    return d;
  };
  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({make4x4(21000, 500), make4x4(21001, 516)});
  BrushRegistry registry;
  auto wb = std::make_unique<WallBrush>("big wall brush", 21000, registry);
  wb->addWallItem(WallAlign::Horizontal, 21000, 10); registry.addBrush(std::move(wb));

  ChunkedMap map; map.createNew(16, 16, 1098);
  map.getOrCreateTile({5, 5, 7})->addItem(makeTyped(21000, cd.getItemTypeByServerId(21000)));
  map.getOrCreateTile({6, 5, 7})->addItem(makeTyped(21001, cd.getItemTypeByServerId(21001)));

  SelectionSettings ss; ss.magic_wand_visual_similarity = true; ss.magic_wand_visual_similarity_threshold = 75;
  SelectionPickContext ctx{}; ctx.selection_settings = &ss; ctx.sprite_manager = &sm; ctx.current_floor = 7;
  SmartSelectionStrategy smart(&cd); MagicWandPreviewCache cache; SelectionService sel;
  const MagicWandSelector::ViewportTileBounds vp{0, 0, 12, 12};

  MagicWandSelector::computePreview(&map, smart, {5, 5, 7}, {16, 16}, ctx, MagicWandMode::Neighbour, vp, false, &registry, &cd, false, cache);
  require(cache.preview.entries.size() == 2u, "Tab hold preview must survive multi-sprite rehash");
  cache.clear(); // Tab off
  MagicWandSelector::computePreview(&map, smart, {5, 5, 7}, {16, 16}, ctx, MagicWandMode::Neighbour, vp, false, &registry, &cd, false, cache);
  MagicWandSelector::select(&map, sel, smart, {5, 5, 7}, {16, 16}, ctx, MagicWandMode::Neighbour, vp, false, &registry, &cd);
  require(cache.preview.entries.size() == 2u && sel.size() == 2u, "Tab on after off must match both 4x4 walls cleanly");
}

void testGroundVisualSimilarityIncludesMatchedGroundBorders() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->addRgba(701, 32, 32, makeSolidNoiseRgba({76, 138, 44}, 6));
  src->addRgba(702, 32, 32, makeSolidNoiseRgba({74, 134, 42}, 5));
  src->addRgba(703, 32, 32, makeSolidNoiseRgba({82, 144, 48}, 6));
  src->addRgba(704, 32, 32, makeSolidNoiseRgba({80, 140, 46}, 5));
  src->addRgba(705, 32, 32, makeSolidNoiseRgba({128, 78, 38}, 5));
  src->addRgba(706, 32, 32, makeSolidNoiseRgba({36, 92, 186}, 5));
  src->addRgba(707, 32, 32, makeSolidNoiseRgba({96, 86, 68}, 5));
  SpriteManager sm(src, true);

  auto mkGround = [](uint16_t id, const char *n, uint32_t sp) {
    ItemDefinition d; d.server_id = id; d.client_id = id; d.name = n;
    d.group = ItemGroup::Ground; d.flags = ItemFlag::FullTile; d.sprite_ids = {sp}; return d;
  };
  auto mkBorder = [](uint16_t id, const char *n, uint32_t sp) {
    ItemDefinition d; d.server_id = id; d.client_id = id; d.name = n;
    d.group = ItemGroup::None; d.flags = ItemFlag::AlwaysOnBottom;
    d.always_on_top_order = 1; d.sprite_ids = {sp}; return d;
  };
  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      mkGround(4526, "grass", 701), mkBorder(4544, "grass border", 702),
      mkGround(3263, "jungle grass", 703), mkBorder(3304, "jungle grass border", 704),
      mkGround(351, "dirt", 705), mkGround(4608, "sea", 706), mkBorder(4644, "sea border", 707),
  });
  BrushRegistry registry;
  auto addGround = [&](const char *name, uint16_t ground_id, uint16_t border_id) {
    auto gb = std::make_unique<Brushes::GroundBrush>(name, ground_id, registry);
    gb->addGroundItem(ground_id, 10);
    if (border_id != 0) {
      Brushes::GroundBrush::BorderRule rule; rule.outer = true;
      rule.block.addItem(Brushes::EdgeType::S, border_id, 10); gb->addBorderRule(rule);
    }
    registry.addBrush(std::move(gb));
  };
  addGround("grass", 4526, 4544); addGround("jungle grass", 3263, 3304);
  addGround("dirt", 351, 0); addGround("sea", 4608, 4644);
  ChunkedMap map; map.createNew(16, 16, 1098);
  auto putTile = [&](int32_t x, uint16_t gid, uint16_t bid = 0) {
    auto *t = map.getOrCreateTile({x, 5, 7});
    t->setGround(makeTyped(gid, cd.getItemTypeByServerId(gid)));
    if (bid != 0) t->addItem(makeTyped(bid, cd.getItemTypeByServerId(bid)));
  };
  putTile(4, 351, 4544); putTile(5, 4526); putTile(6, 4526, 3304);
  putTile(7, 3263); putTile(8, 3263, 4644); putTile(9, 4608);
  SelectionSettings ss; ss.magic_wand_visual_similarity = true; ss.magic_wand_visual_similarity_threshold = 75;
  SelectionPickContext ctx{}; ctx.selection_settings = &ss; ctx.sprite_manager = &sm; ctx.current_floor = 7;
  SmartSelectionStrategy smart(&cd); SelectionService sel; const MagicWandSelector::ViewportTileBounds vp{0, 0, 12, 12};
  for (MagicWandMode mode : {MagicWandMode::Neighbour, MagicWandMode::Viewport}) {
    for (int32_t seed_x : {5, 7}) {
      MagicWandSelector::select(&map, sel, smart, {seed_x, 5, 7}, {16, 16}, ctx, mode, vp, false, &registry, &cd);
      require(sel.size() == 6u && sel.isGroundSelected({5, 5, 7}) && sel.isGroundSelected({6, 5, 7}) &&
                  sel.isGroundSelected({7, 5, 7}) && sel.isGroundSelected({8, 5, 7}) &&
                  sel.isItemSelected({4, 5, 7}, 0) && sel.isItemSelected({6, 5, 7}, 0) &&
                  !sel.isGroundSelected({4, 5, 7}) && !sel.isGroundSelected({9, 5, 7}) && !sel.isItemSelected({8, 5, 7}, 0),
              "visually matched grounds must select both grounds and owned borders symmetrically, excluding dirt/sea");
    }
  }
  ss.magic_wand_visual_similarity = false;
  MagicWandSelector::select(&map, sel, smart, {5, 5, 7}, {16, 16}, ctx, MagicWandMode::Neighbour, vp, false, &registry, &cd);
  require(sel.size() == 3u && sel.isGroundSelected({5, 5, 7}) && sel.isGroundSelected({6, 5, 7}) &&
              sel.isItemSelected({4, 5, 7}, 0) && !sel.isItemSelected({6, 5, 7}, 0) && !sel.isGroundSelected({7, 5, 7}),
          "with visual similarity OFF, only grass grounds and grass border must be selected");
}

void testDistinctGroundBrushesWithSameItemNameDoNotMerge() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->addRgba(711, 32, 32, makeSolidNoiseRgba({136, 140, 142}, 6)); // cool gray (7355)
  src->addRgba(712, 32, 32, makeSolidNoiseRgba({92, 74, 56}, 6));    // warm brown (413)
  SpriteManager sm(src, true);
  auto mkGround = [](uint16_t id, uint32_t sp) {
    ItemDefinition d; d.server_id = id; d.client_id = id; d.name = "stone floor";
    d.group = ItemGroup::Ground; d.flags = ItemFlag::FullTile; d.sprite_ids = {sp}; return d;
  };
  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({mkGround(7355, 711), mkGround(413, 712)});
  BrushRegistry registry;
  auto b1 = std::make_unique<Brushes::GroundBrush>("small tiled gray stone", 7355, registry);
  b1->addGroundItem(7355, 10); registry.addBrush(std::move(b1));
  auto b2 = std::make_unique<Brushes::GroundBrush>("drab tiled stone floor", 413, registry);
  b2->addGroundItem(413, 10); registry.addBrush(std::move(b2));
  ChunkedMap map; map.createNew(16, 16, 1098);
  map.getOrCreateTile({5, 5, 7})->setGround(makeTyped(7355, cd.getItemTypeByServerId(7355)));
  map.getOrCreateTile({6, 5, 7})->setGround(makeTyped(413, cd.getItemTypeByServerId(413)));
  SmartSelectionStrategy smart(&cd); SelectionService sel; const MagicWandSelector::ViewportTileBounds vp{0, 0, 12, 12};
  for (const auto &[vis, thr] : std::vector<std::pair<bool, int>>{{false, 75}, {true, 75}, {true, 95}}) {
    SelectionSettings ss; ss.magic_wand_visual_similarity = vis; ss.magic_wand_visual_similarity_threshold = thr;
    SelectionPickContext ctx{}; ctx.selection_settings = &ss; ctx.sprite_manager = &sm; ctx.current_floor = 7;
    for (MagicWandMode mode : {MagicWandMode::Neighbour, MagicWandMode::Viewport}) {
      for (int32_t sx : {5, 6}) {
        MagicWandSelector::select(&map, sel, smart, {sx, 5, 7}, {16, 16}, ctx, mode, vp, false, &registry, &cd);
        require(sel.size() == 1u && sel.isGroundSelected({sx, 5, 7}),
                "distinct GroundBrushes sharing generic item name must not merge");
      }
    }
  }
}

} // namespace

TME_TEST_MAIN(MagicWandVisualSimilarityTests) {
  try {
    testSignatureOrientationShapeAndMaterialSeparation();
    testVenoreHouseSymmetricMatchingAndCategoryGate();
    testCastleStoneWallAndRailingNoGroundLeak();
    testRockWallAndMountainCliffMatching();
    testPreviewCacheInvalidationAndSettingsTomlRoundTrip();
    testMultiSpriteCacheRehashSafety();
    testGroundVisualSimilarityIncludesMatchedGroundBorders();
    testDistinctGroundBrushesWithSameItemNameDoNotMerge();
    std::cout << "MagicWandVisualSimilarityTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "MagicWandVisualSimilarityTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
