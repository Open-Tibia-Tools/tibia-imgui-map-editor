#include "Rendering/Selection/MagicWandPreviewContour.h"
#include "Rendering/Selection/MagicWandSelector.h"
#include "Rendering/Selection/MagicWandTargetResolver.h"
#include "Rendering/Selection/PixelPerfectSelectionStrategy.h"
#include "Rendering/Selection/SmartSelectionStrategy.h"
#include "Rendering/Selection/SpriteContourBuilder.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Core/FloorVisibilityMode.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Tile.h"
#include "IO/ISpriteSource.h"
#include "Core/FloorIterator.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/Selection/FloorScopeHelper.h"
#include "Services/Selection/SelectionService.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ViewSettings.h"
#include "Tests/TestEntry.h"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <unordered_map>

namespace {

using namespace MapEditor;
using Services::Selection::findSelectedLowerFloorTile;
using Rendering::MagicWandPreviewCache;
using Rendering::MagicWandPreviewContour;
using Rendering::MagicWandSelector;
using Rendering::PixelPerfectSelectionStrategy;
using Rendering::SelectionPickContext;
using Rendering::SmartSelectionStrategy;
using Rendering::SpriteContourBuilder;
using Brushes::BrushRegistry;
using Brushes::WallAlign;
using Brushes::WallBrush;
using Core::FloorVisibilityMode;
using Domain::ChunkedMap;
using Domain::Item;
using Domain::ItemDefinition;
using Domain::ItemFlag;
using Domain::ItemGroup;
using Domain::ItemType;
using Domain::MagicWandMode;
using Domain::Position;
using Domain::SelectionFloorScope;
using Domain::SelectionSettings;
using Core::FloorIterator;
using Services::ClientDataService;
using Services::ConfigService;
using Services::SpriteManager;
using Services::ViewSettings;
using Services::Selection::SelectionService;

void require(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

class SyntheticSpriteSource final : public IO::ISpriteSource {
public:
  void addSolid(uint32_t id, uint16_t w, uint16_t h) {
    IO::DecodedSprite sp{w, h, std::vector<uint8_t>(static_cast<size_t>(w) * h * 4u, 255u)};
    sprites_[id] = std::move(sp);
  }
  uint32_t getSpriteCount() const override { return static_cast<uint32_t>(sprites_.size()); }
  uint32_t getSignature() const override { return 1u; }
  bool isTransparent() const override { return true; }
  std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t id) override {
    auto it = sprites_.find(id); return (it == sprites_.end()) ? std::nullopt : std::optional<IO::DecodedSprite>(it->second);
  }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t id) const override {
    auto it = sprites_.find(id); return (it == sprites_.end()) ? std::pair<uint16_t, uint16_t>{32u, 32u}
                                                               : std::pair<uint16_t, uint16_t>{it->second.width, it->second.height};
  }

private:
  std::unordered_map<uint32_t, IO::DecodedSprite> sprites_;
};

std::unique_ptr<Item> makeTyped(uint16_t sid, const ItemType *type) {
  auto item = std::make_unique<Item>(sid);
  item->setType(type);
  return item;
}

void testFloorVisibilityModeAndPersistence() {
  // FloorIterator ClientVisible vs AllVisible.
  const auto sur_client =
      FloorIterator::calculateRangeWithToggle(5, true, FloorVisibilityMode::ClientVisible);
  require(sur_client.start_z == 7 && sur_client.end_z == 5 && sur_client.super_end_z == 0,
          "ClientVisible surface range must be 7..5 (super 0)");

  const auto und_client =
      FloorIterator::calculateRangeWithToggle(9, true, FloorVisibilityMode::ClientVisible);
  require(und_client.start_z == 11 && und_client.end_z == 9 && und_client.super_end_z == 8,
          "ClientVisible underground range must be 11..9 (super 8)");

  const auto sur_all =
      FloorIterator::calculateRangeWithToggle(5, true, FloorVisibilityMode::AllVisible);
  require(sur_all.start_z == 15 && sur_all.end_z == 5 && sur_all.super_end_z == 5,
          "AllVisible surface range must be 15..5");

  const auto und_all =
      FloorIterator::calculateRangeWithToggle(9, true, FloorVisibilityMode::AllVisible);
  require(und_all.start_z == 15 && und_all.end_z == 9 && und_all.super_end_z == 9,
          "AllVisible underground range must be 15..9");

  const auto off =
      FloorIterator::calculateRangeWithToggle(9, false, FloorVisibilityMode::AllVisible);
  require(off.start_z == 9 && off.end_z == 9 && off.super_end_z == 9,
          "show_all_floors=false must override AllVisible to single floor");

  const auto clamped_low =
      FloorIterator::calculateRangeWithToggle(-3, false, FloorVisibilityMode::AllVisible);
  require(clamped_low.start_z == 0 && clamped_low.end_z == 0 &&
              clamped_low.super_end_z == 0,
          "show_all_floors=false must clamp negative floor to MIN_FLOOR");
  const auto clamped_high =
      FloorIterator::calculateRangeWithToggle(99, false, FloorVisibilityMode::AllVisible);
  require(clamped_high.start_z == 15 && clamped_high.end_z == 15 &&
              clamped_high.super_end_z == 15,
          "show_all_floors=false must clamp floor above MAX_FLOOR");

  require(FloorIterator::getGhostHigherFloor(7, true) == std::optional<int>(6) &&
              !FloorIterator::getGhostHigherFloor(0, true).has_value() &&
              !FloorIterator::getGhostHigherFloor(7, false).has_value() &&
              !FloorIterator::getGhostHigherFloor(16, true).has_value(),
          "getGhostHigherFloor optional contract mismatch");
  require(FloorIterator::getGhostLowerFloor(7, true) == std::optional<int>(8) &&
              !FloorIterator::getGhostLowerFloor(15, true).has_value() &&
              !FloorIterator::getGhostLowerFloor(7, false).has_value() &&
              !FloorIterator::getGhostLowerFloor(-1, true).has_value(),
          "getGhostLowerFloor optional contract mismatch");

  // ViewSettings config default + round-trip.
  {
    ConfigService empty;
    ViewSettings vs;
    vs.loadFromConfig(empty);
    require(vs.show_all_floors,
            "Missing view.show_all_floors config key must default to true (REDUX)");
    require(vs.floor_visibility_mode == FloorVisibilityMode::ClientVisible,
            "Missing view.floor_visibility_mode must default to ClientVisible");
  }
  const auto uniq = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto tmp = std::filesystem::temp_directory_path() /
                   ("tme_floor_vis_mode_test_" + std::to_string(uniq) + ".toml");
  {
    ConfigService w; w.setConfigPath(tmp); ViewSettings vs;
    vs.show_all_floors = false; vs.floor_visibility_mode = FloorVisibilityMode::AllVisible;
    vs.saveToConfig(w); require(w.save(), "Failed to save ViewSettings TOML");
  }
  {
    ConfigService r; r.setConfigPath(tmp); require(r.load(), "Failed to load ViewSettings TOML");
    ViewSettings vs; vs.loadFromConfig(r);
    require(!vs.show_all_floors && vs.floor_visibility_mode == FloorVisibilityMode::AllVisible,
            "ViewSettings floor_visibility_mode round-trip mismatch");
  }
  std::error_code ec; std::filesystem::remove(tmp, ec);
}

void testFindSelectedLowerFloorTile() {
  SelectionService sel;
  ViewSettings vs;
  vs.show_all_floors = true;
  vs.floor_visibility_mode = FloorVisibilityMode::ClientVisible;

  sel.addEntity(Domain::Selection::SelectionEntry::forGround({8, 8, 7}, 100));
  const auto hit_surface = findSelectedLowerFloorTile(sel, {10, 10, 5}, &vs);
  require(hit_surface.has_value() && *hit_surface == Position(8, 8, 7),
          "Surface parallax lookup must find selected (8,8,7) under (10,10,5)");

  vs.show_all_floors = false;
  require(!findSelectedLowerFloorTile(sel, {10, 10, 5}, &vs).has_value(),
          "show_all_floors=false must disable lower-floor drag lookup");

  // Underground floor 14 is hidden in ClientVisible from floor 9, visible in AllVisible.
  sel.clear();
  sel.addEntity(Domain::Selection::SelectionEntry::forGround({10, 10, 14}, 100));
  vs.show_all_floors = true;
  vs.floor_visibility_mode = FloorVisibilityMode::ClientVisible;
  require(!findSelectedLowerFloorTile(sel, {15, 15, 9}, &vs).has_value(),
          "ClientVisible from floor 9 must not find floor 14");

  vs.floor_visibility_mode = FloorVisibilityMode::AllVisible;
  const auto hit_und = findSelectedLowerFloorTile(sel, {15, 15, 9}, &vs);
  require(hit_und.has_value() && *hit_und == Position(10, 10, 14),
          "AllVisible from floor 9 must find underground (10,10,14)");
}

void testMultiFloorMagicWandAndOcclusion() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->addSolid(8001, 32, 32); // wall
  src->addSolid(8002, 32, 32); // roof
  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(8001) && sm.ensureAlphaMaskLoaded(8002),
          "Mask preload failed");

  ClientDataService cd;
  ItemDefinition wall_def;
  wall_def.server_id = 400; wall_def.client_id = 400; wall_def.name = "stone wall";
  wall_def.flags = ItemFlag::Unpassable | ItemFlag::BlockMissiles;
  wall_def.always_on_top_order = 2; wall_def.sprite_ids = {8001};

  ItemDefinition roof_def;
  roof_def.server_id = 900; roof_def.client_id = 900; roof_def.name = "roof";
  roof_def.group = ItemGroup::Ground; roof_def.sprite_ids = {8002};
  cd.getMutableItemDefinitionStore().setItems({wall_def, roof_def});

  BrushRegistry registry;
  auto wall = std::make_unique<WallBrush>("Stone Wall", 400, registry);
  wall->addWallItem(WallAlign::Horizontal, 400, 10);
  registry.addBrush(std::move(wall));

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  // 3-story stacked wall at (10, 10, 5..7) plus deep floor 10 wall (underground).
  for (int16_t z : {5, 6, 7, 10}) {
    map.getOrCreateTile({10, 10, z})->addItem(
        makeTyped(400, cd.getItemTypeByServerId(400)));
  }
  // Distant wall on floor 7 inside viewport.
  map.getOrCreateTile({14, 10, 7})->addItem(
      makeTyped(400, cd.getItemTypeByServerId(400)));

  SelectionSettings ss;
  ss.floor_scope = SelectionFloorScope::VisibleFloors;
  ss.compensated = false; // world-aligned vertical stack at (10,10,5..7)
  ViewSettings vs;
  vs.show_all_floors = true;
  vs.floor_visibility_mode = FloorVisibilityMode::ClientVisible;

  SelectionPickContext ctx{};
  ctx.sprite_manager = &sm;
  ctx.selection_settings = &ss;
  ctx.view_settings = &vs;
  ctx.current_floor = 5;
  ctx.zoom = 1.0f;

  SmartSelectionStrategy smart(&cd);
  SelectionService sel;
  const MagicWandSelector::ViewportTileBounds vp{0, 0, 30, 30};

  // 1) VisibleFloors + ClientVisible + Neighbour (3D BFS): selects floors 5, 6, 7 only.
  MagicWandSelector::select(&map, sel, smart, {10, 10, 5}, {16, 16}, ctx,
                            MagicWandMode::Neighbour, vp, false, &registry, &cd);
  require(sel.isItemSelected({10, 10, 5}, 0) &&
              sel.isItemSelected({10, 10, 6}, 0) &&
              sel.isItemSelected({10, 10, 7}, 0),
          "3D Neighbour VisibleFloors must select stacked wall on floors 5, 6, 7");
  require(!sel.isItemSelected({10, 10, 10}, 0),
          "ClientVisible VisibleFloors must NOT include floor 10");
  require(!sel.isItemSelected({14, 10, 7}, 0),
          "Neighbour must NOT jump to disconnected wall at (14,10,7)");

  // 2) Preview-commit parity & floor_count == 3.
  MagicWandPreviewCache cache;
  MagicWandSelector::computePreview(&map, smart, {10, 10, 5}, {16, 16}, ctx,
                                    MagicWandMode::Neighbour, vp, false,
                                    &registry, &cd, false, cache);
  require(cache.preview.valid && cache.preview.floor_count == 3u &&
              cache.preview.entries.size() == 3u,
          "Multi-floor preview must report floor_count == 3 and 3 entries");

  // 3) VisibleFloors + AllVisible + Viewport: selects 5, 6, 7, 10 AND distant (14,10,7).
  vs.floor_visibility_mode = FloorVisibilityMode::AllVisible;
  MagicWandSelector::select(&map, sel, smart, {10, 10, 5}, {16, 16}, ctx,
                            MagicWandMode::Viewport, vp, false, &registry, &cd);
  require(sel.size() == 5u && sel.isItemSelected({10, 10, 10}, 0) &&
              sel.isItemSelected({14, 10, 7}, 0),
          "AllVisible Viewport must select walls across all visible floors down to 15");

  // 4) AllFloors + ClientVisible: selects floor 10 even while viewing floor 5.
  vs.floor_visibility_mode = FloorVisibilityMode::ClientVisible;
  ss.floor_scope = SelectionFloorScope::AllFloors;
  MagicWandSelector::select(&map, sel, smart, {10, 10, 5}, {16, 16}, ctx,
                            MagicWandMode::Viewport, vp, false, &registry, &cd);
  require(sel.size() == 5u && sel.isItemSelected({10, 10, 10}, 0),
          "AllFloors must select down to floor 15 regardless of ClientVisible");

  // 5) Seed fallback: clicking empty floor 5 directly over (8,8,7) wall hits floor 7.
  map.getOrCreateTile({20, 20, 7})->addItem(
      makeTyped(400, cd.getItemTypeByServerId(400)));
  ss.floor_scope = SelectionFloorScope::VisibleFloors;
  MagicWandSelector::select(&map, sel, smart, {22, 22, 5}, {16, 16}, ctx,
                            MagicWandMode::Neighbour, vp, false, &registry, &cd);
  require(sel.isItemSelected({20, 20, 7}, 0),
          "Magic Wand seed fallback must pick visible lower wall under cursor");

  // 6) Multi-floor occlusion: unselected roof at (22,22,5) hides lower wall (20,20,7).
  map.getOrCreateTile({22, 22, 5})->setGround(
      makeTyped(900, cd.getItemTypeByServerId(900)));
  cache.clear();
  // Select floor 7 wall at (20,20,7) via Neighbour while viewing floor 7.
  PixelPerfectSelectionStrategy pp(&cd);
  MagicWandSelector::computePreview(&map, pp, {20, 20, 7}, {16, 16},
                                    [&]() {
                                      SelectionPickContext c = ctx;
                                      c.current_floor = 7;
                                      return c;
                                    }(),
                                    MagicWandMode::Neighbour, vp, false,
                                    &registry, &cd, false, cache);
  require(cache.preview.use_sprite_silhouettes &&
              cache.preview.unified_mask.isValid(),
          "Lower wall preview from floor 7 must build GPU UnifiedMaskData");

  // Now preview from floor 5 with seed on (10,10,5): check floor 7 wall at (20,20,7)
  // is occluded by roof at (22,22,5) in UnifiedMaskData::packed_r8 ([384..416)).
  cache.clear();
  MagicWandSelector::computePreview(&map, smart, {10, 10, 5}, {16, 16}, ctx,
                                    MagicWandMode::Viewport, vp, false,
                                    &registry, &cd, false, cache);
  require(cache.preview.use_sprite_silhouettes &&
              cache.preview.unified_mask.isValid(),
          "Multi-floor Viewport preview must build unified GPU mask");
  const auto &m = cache.preview.unified_mask;
  using Services::Selection::UnifiedMaskData;
  require(m.origin == Position(10, 10, 5) && m.step == 1,
          "Multi-floor mask must anchor at (10,10,5) with step 1");
  require((m.at(16 - m.min_x, 16 - m.min_y) & UnifiedMaskData::kBitVisible) != 0u,
          "Unoccluded floor-5 wall at (10,10,5) must be kBitVisible");
  size_t occluded_under_roof = 0;
  for (int wy = 384; wy < 416; ++wy) {
    for (int wx = 384; wx < 416; ++wx) {
      const uint8_t b = m.at(wx - m.min_x, wy - m.min_y);
      require((b & UnifiedMaskData::kBitVisible) == 0u,
              "Unselected floor-5 roof must occlude lower selected floor-7 wall");
      if ((b & UnifiedMaskData::kBitOccluded) != 0u) {
        ++occluded_under_roof;
      }
    }
  }
  require(occluded_under_roof == 1024u,
          "Floor-7 wall beneath floor-5 roof must mark all 1024 texels kBitOccluded");
}

void testFarZoomHatchAndStepScaling() {
  require(MagicWandPreviewContour::computeMaskStep(1.0f) == 1, "zoom 1.0 -> step 1");
  require(MagicWandPreviewContour::computeMaskStep(0.5f) == 1, "zoom 0.5 -> step 1");
  require(MagicWandPreviewContour::computeMaskStep(0.25f) == 2, "zoom 0.25 -> step 2");
  require(MagicWandPreviewContour::computeMaskStep(0.05f) == 10, "zoom 0.05 -> step 10");

  require(SpriteContourBuilder::computeHatchPeriodPx(1.0f) == 4, "zoom 1.0 -> period 4");
  require(SpriteContourBuilder::computeHatchPeriodPx(0.10f) == 40, "zoom 0.10 -> period 40");
  require(SpriteContourBuilder::computeHatchPeriodPx(0.05f) == 80, "zoom 0.05 -> period 80");
}

void testWallBrushFriendAndRedirectFamily() {
  ClientDataService cd;
  auto makeDef = [](uint16_t id, const char *name) {
    ItemDefinition d; d.server_id = id; d.client_id = id; d.name = name; d.group = ItemGroup::None; return d;
  };
  cd.getMutableItemDefinitionStore().setItems({
      makeDef(1037, "plaster wall"), makeDef(5146, "damaged plaster wall"), makeDef(3362, "ruin wall"),
      makeDef(6840, "wooden wall"), makeDef(6853, "ornamented wooden wall"), makeDef(1026, "brick wall"),
      makeDef(1933, "mossy wall"),
  });
  BrushRegistry registry;
  auto addWall = [&](const char *name, uint16_t id, const char *redir = nullptr, const char *fr = nullptr) {
    auto b = std::make_unique<WallBrush>(name, id, registry);
    b->addWallItem(WallAlign::Horizontal, id, 10);
    if (redir) b->addRedirectName(redir);
    if (fr) b->addFriendName(fr);
    registry.addBrush(std::move(b));
  };
  addWall("plaster wall", 1037); addWall("damaged plaster wall", 5146, "plaster wall");
  addWall("ruin wall", 3362, "plaster wall"); addWall("wooden wall", 6840);
  addWall("ornamented wooden wall", 6853, nullptr, "wooden wall"); addWall("brick wall", 1026, "", "");
  auto deco = std::make_unique<Brushes::WallDecorationBrush>("mossy wall", 1933, registry);
  deco->addWallItem(WallAlign::Horizontal, 1933, 10); registry.addBrush(std::move(deco));

  ChunkedMap map; map.createNew(32, 32, 1098);
  auto put = [&](int32_t x, int32_t y, int16_t z, uint16_t id) {
    map.getOrCreateTile({x, y, z})->addItem(makeTyped(id, cd.getItemTypeByServerId(id)));
  };
  put(5, 5, 7, 5146); put(6, 5, 7, 1037); put(6, 5, 7, 1933); put(7, 5, 7, 3362);
  put(8, 5, 7, 1026); put(6, 5, 6, 3362); put(12, 5, 7, 6840); put(13, 5, 7, 6853);

  SelectionSettings ss; ss.floor_scope = SelectionFloorScope::CurrentFloor; ss.compensated = true;
  ViewSettings vs; vs.show_all_floors = true; vs.floor_visibility_mode = FloorVisibilityMode::ClientVisible;
  SelectionPickContext ctx{}; ctx.selection_settings = &ss; ctx.view_settings = &vs; ctx.current_floor = 7;
  SmartSelectionStrategy smart(&cd); SelectionService sel;
  const MagicWandSelector::ViewportTileBounds vp{0, 0, 20, 20};

  const auto plaster_target = Rendering::MagicWandTargetResolver::resolve(
      map, Domain::Selection::SelectionEntry::forItem({6, 5, 7}, 0, 1037), {6, 5, 7}, &registry, &cd, true, true);
  require(plaster_target.kind == Rendering::MagicWandTargetKind::WallBrush && plaster_target.wall_family.size() == 3u,
          "plaster wall must resolve transitive 3-brush family without WallDecoration");

  for (MagicWandMode mode : {MagicWandMode::Neighbour, MagicWandMode::Viewport}) {
    ss.floor_scope = SelectionFloorScope::CurrentFloor; ctx.current_floor = 7;
    MagicWandSelector::select(&map, sel, smart, {5, 5, 7}, {16, 16}, ctx, mode, vp, false, &registry, &cd);
    require(sel.size() == 3u && sel.isItemSelected({5, 5, 7}, 0) &&
                sel.isItemSelected({6, 5, 7}, 0) && sel.isItemSelected({7, 5, 7}, 0),
            "damaged plaster wall must transitively select plaster and ruin walls");
    require(!sel.isItemSelected({6, 5, 7}, 1) && !sel.isItemSelected({8, 5, 7}, 0) &&
                !sel.isItemSelected({12, 5, 7}, 0),
            "wall family must exclude decoration, brick wall, and wooden walls");

    ss.floor_scope = SelectionFloorScope::VisibleFloors; ss.compensated = false; ctx.current_floor = 6;
    MagicWandSelector::select(&map, sel, smart, {6, 5, 6}, {16, 16}, ctx, mode, vp, false, &registry, &cd);
    require(sel.size() == 4u && sel.isItemSelected({6, 5, 6}, 0) &&
                sel.isItemSelected({5, 5, 7}, 0) && sel.isItemSelected({6, 5, 7}, 0) &&
                sel.isItemSelected({7, 5, 7}, 0),
            "VisibleFloors wall family must include connected walls on floors 6 and 7");

    ss.floor_scope = SelectionFloorScope::CurrentFloor; ctx.current_floor = 7;
    MagicWandSelector::select(&map, sel, smart, {6, 5, 7}, {16, 16}, ctx, mode, vp, false, &registry, &cd);
    require(sel.size() == 1u && sel.isItemSelected({6, 5, 7}, 1),
            "WallDecorationBrush must select only mossy wall, never WallBrush items");

    MagicWandSelector::select(&map, sel, smart, {12, 5, 7}, {16, 16}, ctx, mode, vp, false, &registry, &cd);
    require(sel.size() == 2u && sel.isItemSelected({12, 5, 7}, 0) && sel.isItemSelected({13, 5, 7}, 0),
            "wooden wall must select friend ornamented wooden wall");

    MagicWandSelector::select(&map, sel, smart, {8, 5, 7}, {16, 16}, ctx, mode, vp, false, &registry, &cd);
    require(sel.size() == 1u && sel.isItemSelected({8, 5, 7}, 0),
            "brick wall with empty friend/redirect names must remain isolated");
  }
}

void testBrushOverwriteScrubsDanglingBindings() {
  BrushRegistry registry;
  auto b1 = std::make_unique<WallBrush>("dup mossy", 8167, registry);
  auto *b1_ptr = b1.get();
  b1->addWallItem(WallAlign::Horizontal, 8167, 10);
  b1->addWallItem(WallAlign::Vertical, 8140, 10);
  registry.registerCreatureBinding("swamp rat", b1_ptr);
  registry.addBrush(std::move(b1));

  auto b2 = std::make_unique<WallBrush>("dup mossy", 8167, registry);
  auto *b2_ptr = b2.get();
  b2->addWallItem(WallAlign::Horizontal, 8167, 10);
  registry.addBrush(std::move(b2)); // Destroys b1; must scrub all bindings to b1.

  const auto b8167 = registry.getBrushesForItem(8167);
  require(b8167.size() == 1u && b8167[0] == b2_ptr && registry.getBrushForItem(8167) == b2_ptr,
          "overwritten brush must leave only live replacement binding on 8167");
  require(registry.getBrushesForItem(8140).empty() && registry.getBrushForItem(8140) == nullptr,
          "overwritten brush must remove stale binding on 8140");
  require(registry.getBrushForCreatureAny("swamp rat") == nullptr,
          "overwritten brush must remove stale creature binding");

  ChunkedMap map; map.createNew(16, 16, 1098);
  auto *t_live = map.getOrCreateTile({2, 2, 7}); t_live->addItem(std::make_unique<Item>(8167));
  auto *t_gone = map.getOrCreateTile({3, 2, 7}); t_gone->addItem(std::make_unique<Item>(8140));
  require(Rendering::MagicWandTargetResolver::tileHasWallOrDoor(*t_live, &registry, nullptr),
          "tileHasWallOrDoor must return true for live replacement wall binding");
  require(!Rendering::MagicWandTargetResolver::tileHasWallOrDoor(*t_gone, &registry, nullptr),
          "tileHasWallOrDoor must safely return false for scrubbed binding 8140");
}

void testCompensatedRoomAndUpward3DBfs() {
  ClientDataService cd;
  ItemDefinition floor_d, wall_d;
  floor_d.server_id = 200; floor_d.client_id = 200; floor_d.name = "floor"; floor_d.group = ItemGroup::Ground;
  wall_d.server_id = 400; wall_d.client_id = 400; wall_d.name = "stone wall";
  wall_d.flags = ItemFlag::Unpassable | ItemFlag::BlockMissiles; wall_d.always_on_top_order = 2;
  cd.getMutableItemDefinitionStore().setItems({floor_d, wall_d});
  BrushRegistry registry;
  auto gb = std::make_unique<Brushes::GroundBrush>("floor", 200, registry);
  gb->addGroundItem(200, 10); registry.addBrush(std::move(gb));
  auto wb = std::make_unique<WallBrush>("stone wall", 400, registry);
  wb->addWallItem(WallAlign::Horizontal, 400, 10); registry.addBrush(std::move(wb));

  ChunkedMap map; map.createNew(48, 48, 1098);
  auto mkRoom = [&](int32_t x0, int32_t y0, int16_t z) {
    for (int32_t y = y0; y <= y0 + 4; ++y)
      for (int32_t x = x0; x <= x0 + 4; ++x) {
        auto *t = map.getOrCreateTile({x, y, z});
        t->setGround(makeTyped(200, cd.getItemTypeByServerId(200)));
        if (x == x0 || x == x0 + 4 || y == y0 || y == y0 + 4)
          t->addItem(makeTyped(400, cd.getItemTypeByServerId(400)));
      }
  };
  mkRoom(8, 8, 5); // center (10,10,5)
  mkRoom(6, 6, 7); // compensated center (8,8,7); note (10,10,7) is a WALL
  map.getOrCreateTile({11, 10, 7})->setGround(makeTyped(200, cd.getItemTypeByServerId(200)));
  // Upward 3D BFS chain from (20,20,7) under empty (22,22,5) up to (23,22,5).
  for (const Position p : {Position{20, 20, 7}, Position{21, 21, 6}, Position{22, 21, 6}, Position{23, 22, 5}})
    map.getOrCreateTile(p)->addItem(makeTyped(400, cd.getItemTypeByServerId(400)));

  SelectionSettings ss; ss.floor_scope = SelectionFloorScope::VisibleFloors; ss.compensated = true;
  ViewSettings vs; vs.show_all_floors = true; vs.floor_visibility_mode = FloorVisibilityMode::ClientVisible;
  SelectionPickContext ctx{}; ctx.selection_settings = &ss; ctx.view_settings = &vs; ctx.current_floor = 5;
  SmartSelectionStrategy smart(&cd); SelectionService sel; const MagicWandSelector::ViewportTileBounds vp{0, 0, 32, 32};

  MagicWandSelector::select(&map, sel, smart, {10, 10, 5}, {16, 16}, ctx, MagicWandMode::Viewport, vp, false, &registry, &cd, true);
  require(sel.isGroundSelected({8, 8, 7}) && !sel.isGroundSelected({11, 10, 7}),
          "Compensated lower-floor room seed must select (8,8,7) and exclude outside (11,10,7)");

  MagicWandSelector::select(&map, sel, smart, {22, 22, 5}, {16, 16}, ctx, MagicWandMode::Neighbour, vp, false, &registry, &cd, false);
  require(sel.isItemSelected({20, 20, 7}, 0) && sel.isItemSelected({21, 21, 6}, 0) &&
              sel.isItemSelected({22, 21, 6}, 0) && sel.isItemSelected({23, 22, 5}, 0),
          "3D BFS from lower-floor hit must climb upward across compensated visible floors");
}

} // namespace

TME_TEST_MAIN(MultiFloorSelectionTests) {
  try {
    testFloorVisibilityModeAndPersistence();
    testFindSelectedLowerFloorTile();
    testMultiFloorMagicWandAndOcclusion();
    testFarZoomHatchAndStepScaling();
    testWallBrushFriendAndRedirectFamily();
    testBrushOverwriteScrubsDanglingBindings();
    testCompensatedRoomAndUpward3DBfs();
    std::cout << "MultiFloorSelectionTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "MultiFloorSelectionTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
