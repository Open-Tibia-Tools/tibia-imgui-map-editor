#include "Rendering/Selection/UnifiedSilhouetteMask.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/HighlightSettings.h"
#include "Core/RenderLodPolicy.h"
#include "Domain/ChunkedMap.h"
#include "Domain/CompositeTileOverrideProvider.h"
#include "Domain/Creature.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/ITileOverrideProvider.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Presentation/Overlays/CreatureHudOverlay.h"
#include "Presentation/Overlays/MissingGroundOverlay.h"
#include "Presentation/Overlays/PreviewOverlay.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/DoodadBrushPreviewProvider.h"
#include "Services/Preview/PreviewTileOverrideProvider.h"
#include "Services/Preview/PreviewTypes.h"
#include "Services/Preview/RawBrushPreviewProvider.h"
#include "Services/Preview/ZoneBrushPreviewProvider.h"
#include "Services/ViewSettings.h"
#include "Tests/MockSpriteSource.h"
#include "Tests/SilhouetteTestHelpers.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <imgui.h>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Services::Preview;
using namespace MapEditor::AppLogic;
using namespace MapEditor::Rendering;
using Presentation::CreatureHudOverlay;
using Services::ClientDataService;
using Services::SpriteManager;
using Services::ViewSettings;
using TestSupport::makeSimpleDef;
using TestSupport::MockSpriteSource;
using TestSupport::require;
using TestSupport::TestCamera;

struct TestFixtures {
  std::shared_ptr<MockSpriteSource> sprite_source;
  std::unique_ptr<SpriteManager> sprite_manager;
  ClientDataService client_data;

  TestFixtures() : sprite_source(std::make_shared<MockSpriteSource>()) {
    for (uint32_t sid : {1001u, 1002u, 1003u, 1004u, 1005u})
      sprite_source->addSolid(sid);
    sprite_source->addRect(1006u, 0, 0, 16, 32);
    sprite_manager = std::make_unique<SpriteManager>(sprite_source);
    for (uint32_t sid : {1001u, 1002u, 1003u, 1004u, 1005u, 1006u})
      require(sprite_manager->ensureAlphaMaskLoaded(sid), "preload mask failed");
    client_data.getMutableItemDefinitionStore().setItems({
        makeSimpleDef(100, ItemGroup::Ground, 1001u),
        makeSimpleDef(101, ItemGroup::Ground, 1002u),
        makeSimpleDef(200, ItemGroup::None, 1003u),
        makeSimpleDef(201, ItemGroup::None, 1004u),
        makeSimpleDef(202, ItemGroup::None, 1005u),
        makeSimpleDef(300, ItemGroup::Ground, 1006u),
    });
  }

  std::unique_ptr<Item> makeItem(uint16_t id) const {
    return TestSupport::makeItem(client_data, id);
  }

  std::unique_ptr<Creature> makeCreature(const char *name, Position p,
                                         bool is_npc = false) const {
    auto c = std::make_unique<Creature>(name, 60, 2, is_npc);
    c->setPosition(p);
    return c;
  }
};

class SingleTileOverride final : public ITileOverrideProvider {
public:
  static SingleTileOverride makeDelete(Position pos) {
    return {pos, TileOverrideKind::Delete, std::nullopt};
  }
  static SingleTileOverride makeReplace(Position pos, Tile tile) {
    return {pos, TileOverrideKind::Replace, std::move(tile)};
  }
  bool hasOverridesInChunk(int32_t cx, int32_t cy, int16_t z) const noexcept override {
    return z == target_.z && cx == (target_.x >> 5) && cy == (target_.y >> 5);
  }
  const Tile *findOverrideTile(int32_t x, int32_t y, int16_t z) const noexcept override {
    return (kind_ == TileOverrideKind::Replace && tile_ &&
            x == target_.x && y == target_.y && z == target_.z) ? &*tile_ : nullptr;
  }
  TileOverrideView resolveOverride(int32_t x, int32_t y, int16_t z) const noexcept override {
    if (x != target_.x || y != target_.y || z != target_.z) return {};
    return {.kind = kind_, .tile = (kind_ == TileOverrideKind::Replace && tile_) ? &*tile_ : nullptr};
  }
  void collectOverrideChunks(int32_t min_cx, int32_t min_cy, int32_t max_cx,
                             int32_t max_cy, int16_t z,
                             std::vector<std::pair<int32_t, int32_t>> &out) const override {
    const int32_t cx = target_.x >> 5, cy = target_.y >> 5;
    if (z == target_.z && cx >= min_cx && cx <= max_cx && cy >= min_cy && cy <= max_cy)
      out.emplace_back(cx, cy);
  }

private:
  SingleTileOverride(Position pos, TileOverrideKind kind, std::optional<Tile> tile)
      : target_(pos), kind_(kind), tile_(std::move(tile)) {}
  Position target_{};
  TileOverrideKind kind_ = TileOverrideKind::Delete;
  std::optional<Tile> tile_;
};

void testSnapshotTileAndTranslucentVsSolid() {
  TestFixtures fx;
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position primary_pos{10, 10, 7}, neighbor_pos{11, 10, 7};
  auto *t_primary = map.getOrCreateTile(primary_pos);
  t_primary->setGround(fx.makeItem(100));
  t_primary->addItemDirect(fx.makeItem(201));
  t_primary->setCreature(fx.makeCreature("Dragon", primary_pos, false));
  map.getOrCreateTile(neighbor_pos)->setGround(fx.makeItem(100));

  auto addRoleItem = [](PreviewTileData &t, uint32_t id, PreviewItemRole role) {
    t.addItem(id, 0, 0.0f, std::nullopt, role);
  };
  PreviewTileData p_tile(0, 0, 0), n_tile(1, 0, 0);
  p_tile.replace_map_hooks = p_tile.is_primary_footprint = true;
  addRoleItem(p_tile, 101u, PreviewItemRole::Primary);
  addRoleItem(p_tile, 201u, PreviewItemRole::ContextExisting);
  n_tile.replace_map_hooks = true;
  n_tile.is_primary_footprint = false;
  addRoleItem(n_tile, 100u, PreviewItemRole::ContextExisting);
  addRoleItem(n_tile, 200u, PreviewItemRole::AutoBorderDelta);

  const std::vector<PreviewTileData> tiles{p_tile, n_tile};
  PreviewTileOverrideProvider provider;
  require(provider.rebuild(map, &fx.client_data, tiles, primary_pos, false, 1u,
                           10u, map.getRevision()) &&
              provider.isActive() && provider.hasAnyPrimary() &&
              provider.hasAnyAutoborder() && !provider.hasAnyAlert() &&
              provider.hasCreatureOverridesInChunk(primary_pos.x >> 5,
                                                   primary_pos.y >> 5, 7),
          "Solid autoborder snapshot flags + creature chunk check failed");

  const TileOverrideView pv_solid =
      provider.resolveOverride(primary_pos.x, primary_pos.y, primary_pos.z);
  require(pv_solid.kind == TileOverrideKind::Replace && pv_solid.tile &&
              pv_solid.tile->getGround() &&
              pv_solid.tile->getGround()->getServerId() == 101u &&
              pv_solid.tile->getItemCount() == 1u &&
              pv_solid.tile->getItems()[0]->getServerId() == 201u &&
              pv_solid.tile->getMonster() &&
              pv_solid.tile->getMonster()->name == "Dragon" &&
              pv_solid.underlay_ground == nullptr &&
              std::abs(pv_solid.translucent_alpha - 1.0f) < 1e-5f &&
              pv_solid.ground_translucent && !pv_solid.isItemTranslucent(0u) &&
              !pv_solid.creature_translucent,
          "Solid snapshot content, creature preservation & alpha check failed");

  const uint64_t rev_solid = provider.getRevision();
  require(provider.rebuild(map, &fx.client_data, tiles, primary_pos, false, 1u,
                           10u, map.getRevision()) &&
              provider.getRevision() == rev_solid,
          "O(1) steady-frame cache hit must preserve revision");
  require(provider.rebuild(map, &fx.client_data, tiles, primary_pos, true, 1u,
                           10u, map.getRevision()) &&
              provider.getRevision() > rev_solid,
          "Translucent mode toggle must rebuild and bump revision");

  const TileOverrideView pv_trans =
      provider.resolveOverride(primary_pos.x, primary_pos.y, primary_pos.z);
  require(std::abs(pv_trans.translucent_alpha -
                   PreviewTileOverrideProvider::kModernTranslucentAlpha) < 1e-5f &&
              pv_trans.ground_translucent && pv_trans.underlay_ground != nullptr &&
              pv_trans.underlay_ground != t_primary->getGround() &&
              pv_trans.underlay_ground->getServerId() == 100u &&
              !pv_trans.isItemTranslucent(0u) && !pv_trans.creature_translucent,
          "Translucent snapshot must own cloned underlay & keep context 1.0x");

  map.removeTile(primary_pos);
  require(provider.resolveOverride(primary_pos.x, primary_pos.y, primary_pos.z)
                  .underlay_ground != nullptr &&
              provider.resolveOverride(primary_pos.x, primary_pos.y, primary_pos.z)
                      .underlay_ground->getServerId() == 100u,
          "Owned underlay_ground must remain valid after ChunkedMap removal");

  std::vector<Position> chunk_pos;
  provider.collectOverridePositionsInChunk(primary_pos.x >> 5,
                                           primary_pos.y >> 5, 7, chunk_pos);
  require(chunk_pos.size() == 2u, "collectOverridePositionsInChunk count != 2");

  const TileOverrideView nv_trans =
      provider.resolveOverride(neighbor_pos.x, neighbor_pos.y, neighbor_pos.z);
  const auto *n_roles = provider.findTileRoles(neighbor_pos);
  require(nv_trans.kind == TileOverrideKind::Replace && n_roles &&
              n_roles->item_roles.size() == 1u &&
              n_roles->item_roles[0] == PreviewItemRole::AutoBorderDelta &&
              !nv_trans.ground_translucent && !nv_trans.underlay_ground &&
              nv_trans.isItemTranslucent(0u),
          "Neighbor AutoBorderDelta role & translucency mask must align 1:1");

  const uint64_t rev_trans = provider.getRevision();
  require(provider.rebuild(map, &fx.client_data, tiles, {12, 10, 7}, true, 1u,
                           10u, map.getRevision()) &&
              provider.getRevision() > rev_trans,
          "Moving anchor must bump revision");

  const Position dual_pos{15, 15, 7};
  auto *t_dual = map.getOrCreateTile(dual_pos);
  t_dual->setGround(fx.makeItem(100));
  t_dual->setCreature(fx.makeCreature("Demon", dual_pos, false));
  t_dual->setCreature(fx.makeCreature("Guide", dual_pos, true));
  PreviewTileData dual_pt(0, 0, 0);
  dual_pt.replace_map_hooks = true;
  addRoleItem(dual_pt, 100u, PreviewItemRole::ContextExisting);
  dual_pt.creature_name = "Hero";
  dual_pt.creature_is_npc = false;
  dual_pt.creature_role = PreviewItemRole::Primary;
  require(provider.rebuild(map, &fx.client_data, {dual_pt}, dual_pos, false,
                           9u, 11u, map.getRevision()),
          "Dual-creature snapshot rebuild failed");
  const auto dual_v = provider.resolveOverride(dual_pos.x, dual_pos.y, dual_pos.z);
  require(dual_v.tile && dual_v.tile->getMonster() &&
              dual_v.tile->getMonster()->name == "Hero" &&
              dual_v.tile->getNpc() && dual_v.tile->getNpc()->name == "Guide",
          "Snapshot replacing Monster must preserve opposite-kind NPC");
}

void testAutoborderDoomedGhostsAndAlignedMorphs() {
  TestFixtures fx;
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  Brushes::BrushRegistry reg;
  reg.setClientDataService(&fx.client_data);
  auto dirt_b = std::make_unique<Brushes::GroundBrush>("dirt", 100, reg);
  auto *dirt = dirt_b.get();
  dirt->addGroundItem(100, 10);
  dirt->setZOrder(100);
  reg.addBrush(std::move(dirt_b));

  auto grass_b = std::make_unique<Brushes::GroundBrush>("grass", 101, reg);
  auto *grass = grass_b.get();
  grass->addGroundItem(101, 10);
  grass->setZOrder(200);
  Brushes::BorderBlock gb;
  gb.addItem(Brushes::EdgeType::E, 201u, 1u);
  gb.addItem(Brushes::EdgeType::W, 200u, 1u);
  reg.registerBorderTemplate(1u, gb);
  grass->addBorderRule({gb, true, false, "", "", false});
  grass->addBorderRule({gb, true, false, "", "", true});
  reg.addBrush(std::move(grass_b));

  auto wall_b = std::make_unique<Brushes::WallBrush>("wall", 200, reg);
  auto *wall = wall_b.get();
  for (int a = 0; a < static_cast<int>(Brushes::WallBrush::kWallAlignCount); ++a)
    wall->addWallItem(static_cast<Brushes::WallAlign>(a),
                      (a == static_cast<int>(Brushes::WallAlign::Pole)) ? 201u
                                                                        : 200u,
                      1u);
  reg.addBrush(std::move(wall_b));

  Services::BrushSettingsService bsettings;
  bsettings.setStandardSize(0);
  PreviewTileOverrideProvider provider;

  auto runAb = [&](const Brushes::IBrush *b, Position pos, bool translucent,
                   uint32_t mods, uint64_t rev, const char *err) {
    AutoborderBrushPreviewProvider ab(b, &bsettings, &map, &reg,
                                      &fx.client_data);
    if (mods != 0u) ab.updateModifiers(mods);
    ab.updateCursorPosition(pos);
    ab.prepare();
    require(provider.rebuild(map, &fx.client_data, ab.getTiles(), pos,
                             translucent, rev, rev + 10u, map.getRevision()),
            err);
  };
  auto nearEq = [](float a, float b) noexcept { return std::abs(a - b) < 1e-5f; };

  // Ground Pac-Man: unchanged Dirt 100 stays ContextExisting/opaque; newly added
  // foreign Grass border 201 is AutoBorderDelta/translucent.
  const Position pac_pos{25, 20, 7}, pac_east{26, 20, 7};
  map.getOrCreateTile(pac_pos)->setGround(fx.makeItem(100));
  map.getOrCreateTile(pac_east)->setGround(fx.makeItem(101));
  runAb(dirt, pac_pos, true, 0u, 15u, "Ground Pac-Man rebuild failed");
  const auto *pac_r = provider.findTileRoles(pac_pos);
  const auto pac_v = provider.resolveOverride(pac_pos.x, pac_pos.y, pac_pos.z);
  require(pac_r && pac_r->ground_role == PreviewItemRole::ContextExisting &&
              !pac_r->has_primary_target && pac_r->item_roles.size() == 1u &&
              pac_r->item_roles[0] == PreviewItemRole::AutoBorderDelta &&
              pac_r->has_autoborder_target && !pac_v.ground_translucent &&
              pac_v.underlay_ground == nullptr && pac_v.isItemTranslucent(0u),
          "Ground Pac-Man: unchanged Dirt ContextExisting + foreign border AutoBorderDelta");

  // (a) Pure removed neighbor border + (b) Removed footprint non-ground border.
  const Position ab_p{20, 20, 7}, ab_w{19, 20, 7};
  auto *t_abp = map.getOrCreateTile(ab_p), *t_abw = map.getOrCreateTile(ab_w);
  t_abp->setGround(fx.makeItem(101));
  t_abp->addItemDirect(fx.makeItem(200));
  t_abw->setGround(fx.makeItem(100));
  t_abw->addItemDirect(fx.makeItem(201));
  runAb(dirt, ab_p, false, 0u, 16u, "Removed border rebuild failed");
  const auto *ab_pr = provider.findTileRoles(ab_p), *ab_nr = provider.findTileRoles(ab_w);
  const auto ab_pv = provider.resolveOverride(ab_p.x, ab_p.y, ab_p.z);
  const auto ab_nv = provider.resolveOverride(ab_w.x, ab_w.y, ab_w.z);
  require(ab_pr && ab_pr->ground_role == PreviewItemRole::Primary &&
              ab_pr->has_primary_target && ab_pr->has_alert_target &&
              ab_pv.isItemDoomed(0u) && !ab_pv.isItemTranslucent(0u),
          "(b) Footprint removed border must emit Doomed + Primary");
  require(ab_nr && ab_nr->has_alert_target && !ab_nr->has_autoborder_target &&
              ab_nv.kind == TileOverrideKind::Replace && ab_nv.tile &&
              ab_nv.tile->getItemCount() == 1u &&
              ab_nv.tile->getItems()[0]->getServerId() == 201u &&
              ab_nv.isItemDoomed(0u) && !ab_nv.isItemTranslucent(0u) &&
              ab_nv.hide_doomed,
          "(a) Pure removed neighbor border must emit hidden Doomed slot");

  // (c) Mixed neighbor (Doomed 201 before AutoBorderDelta 200) + independent alpha.
  const Position mix_p{30, 20, 7}, mix_e{31, 20, 7};
  map.getOrCreateTile(mix_p)->setGround(fx.makeItem(100));
  auto *t_mixe = map.getOrCreateTile(mix_e);
  t_mixe->setGround(fx.makeItem(100));
  t_mixe->addItemDirect(fx.makeItem(201));
  runAb(grass, mix_p, true, 0u, 17u, "Mixed neighbor rebuild failed");
  const auto *mix_nr = provider.findTileRoles(mix_e);
  const auto mix_nv = provider.resolveOverride(mix_e.x, mix_e.y, mix_e.z);
  require(mix_nr && mix_nr->has_autoborder_target && mix_nr->has_alert_target &&
              mix_nr->item_roles.size() == 2u &&
              mix_nr->item_roles[0] == PreviewItemRole::Doomed &&
              mix_nr->item_roles[1] == PreviewItemRole::AutoBorderDelta &&
              mix_nv.isItemDoomed(0u) && !mix_nv.isItemTranslucent(0u) &&
              !mix_nv.isItemDoomed(1u) && mix_nv.isItemTranslucent(1u) &&
              nearEq(mix_nv.translucent_alpha, PreviewTileOverrideProvider::kModernTranslucentAlpha) &&
              mix_nv.hide_doomed,
          "(c) Mixed neighbor must order Doomed before AutoBorderDelta");

  // (d) Pruned void neighbor (diff.after == nullptr -> Replace Doomed ghost).
  const Position prn_p{36, 20, 7}, prn_w{35, 20, 7};
  map.getOrCreateTile(prn_p)->setGround(fx.makeItem(101));
  map.getOrCreateTile(prn_w)->addItemDirect(fx.makeItem(201));
  runAb(dirt, prn_p, false, 0u, 18u, "Pruned neighbor rebuild failed");
  const auto *prn_nr = provider.findTileRoles(prn_w);
  const auto prn_nv = provider.resolveOverride(prn_w.x, prn_w.y, prn_w.z);
  require(prn_nr && prn_nr->has_alert_target &&
              prn_nv.kind == TileOverrideKind::Replace && prn_nv.isItemDoomed(0u),
          "(d) Pruned void neighbor must emit Replace Doomed ghost + alert");
  // (e) isErase unified Doomed + Surviving + AutoBorderDelta.
  const Position er_p{40, 20, 7}, er_e{41, 20, 7};
  auto *t_erp = map.getOrCreateTile(er_p);
  t_erp->setGround(fx.makeItem(101));
  t_erp->addItemDirect(fx.makeItem(202));
  map.getOrCreateTile(er_e)->setGround(fx.makeItem(101));
  runAb(grass, er_p, false, Brushes::Modifiers::Ctrl, 19u, "Unified erase failed");
  const auto *er_pr = provider.findTileRoles(er_p);
  const auto er_pv = provider.resolveOverride(er_p.x, er_p.y, er_p.z);
  require(er_pr && er_pr->ground_role == PreviewItemRole::Doomed &&
              er_pr->has_alert_target && er_pr->has_autoborder_target &&
              er_pv.ground_doomed && !er_pv.ground_translucent &&
              er_pv.kind == TileOverrideKind::Replace,
          "(e) Ctrl-Erase must emit Doomed ground + Surviving + AutoBorderDelta");

  // (f) Wall aligned morph: NO false Doomed ghost on connected neighbor.
  const Position wl_p{45, 20, 7}, wl_e{46, 20, 7};
  map.getOrCreateTile(wl_p)->setGround(fx.makeItem(100));
  auto *t_wle = map.getOrCreateTile(wl_e);
  t_wle->setGround(fx.makeItem(100));
  t_wle->addItemDirect(fx.makeItem(201));
  runAb(wall, wl_p, false, 0u, 20u, "Wall aligned morph rebuild failed");
  const auto *wl_nr = provider.findTileRoles(wl_e);
  const auto wl_nv = provider.resolveOverride(wl_e.x, wl_e.y, wl_e.z);
  require(wl_nr && wl_nr->has_autoborder_target && !wl_nr->has_alert_target &&
              !wl_nv.hasAnyDoomedItem() && wl_nv.tile &&
              wl_nv.tile->getItemCount() == 1u &&
              wl_nv.tile->getItems()[0]->getServerId() == 200u,
          "(f) Wall aligned morph must NOT emit false Doomed ghost");

  // (g) Preview Border Option 2 (RME Redux parity): OFF disables live border
  // simulation (footprint only + Outline style, never Ghost), commit still borders,
  // and Eraser live-toggles on the same AutoborderBrushPreviewProvider instance.
  const Position pb_c{50, 20, 7}, pb_e{51, 20, 7}, er_live{55, 20, 7};
  map.getOrCreateTile(pb_c)->setGround(fx.makeItem(100));
  map.getOrCreateTile(pb_e)->setGround(fx.makeItem(100));
  bsettings.setAutoBorder(true);
  bsettings.setPreviewBorder(true);
  AutoborderBrushPreviewProvider abPb(grass, &bsettings, &map, &reg, &fx.client_data);
  abPb.updateCursorPosition(pb_c);
  abPb.prepare();
  require(abPb.getStyle() == PreviewStyle::Outline && abPb.getTiles().size() >= 2u,
          "(g) previewBorder=true must emit footprint + neighbor border (Outline)");
  bsettings.setPreviewBorder(false);
  abPb.prepare();
  const auto &directTiles = abPb.getTiles();
  require(abPb.getStyle() == PreviewStyle::Outline && directTiles.size() == 1u &&
              directTiles[0].relativePosition == Position{0, 0, 0} &&
              directTiles[0].items.size() == 1u && directTiles[0].items[0].itemId == 101u,
          "(g) previewBorder=false must emit direct footprint only (Outline, no Ghost)");
  Services::Autoborder::AutoborderEngine commitEngine;
  Services::Autoborder::PlacementIntent commitIntent;
  commitIntent.brush = grass;
  commitIntent.positions = {pb_c};
  commitIntent.context.brushSettings = &bsettings;
  commitIntent.context.brushRegistry = &reg;
  commitIntent.context.clientData = &fx.client_data;
  commitIntent.context.activeStrokeBrush = grass;
  Services::Autoborder::AutoborderScratch commitScratch;
  Services::Autoborder::TileDiffList commitDiffs;
  commitEngine.planInto(map, commitIntent, commitScratch, commitDiffs, false);
  require(commitDiffs.size() >= 2u,
          "(g) commit planInto() must still apply neighbor borders when previewBorder=false");

  auto *erTile = map.getOrCreateTile(er_live);
  erTile->setGround(fx.makeItem(100));
  erTile->addItemDirect(fx.makeItem(202));
  Brushes::EraserBrush eraser;
  Services::Preview::BrushPreviewFactory factory;
  auto erProv = factory.createProvider(&eraser, &bsettings, &map, &reg, &fx.client_data);
  require(dynamic_cast<AutoborderBrushPreviewProvider *>(erProv.get()) != nullptr,
          "(g) Eraser factory must create AutoborderBrushPreviewProvider when map!=null");
  erProv->updateCursorPosition(er_live);
  erProv->prepare();
  const auto &erOff = erProv->getTiles();
  require(erOff.size() == 1u && erOff[0].items.empty() && erOff[0].removed_items.empty() &&
              erOff[0].is_erase_footprint && erOff[0].zone_color != 0u,
          "(g) Eraser previewBorder=false must render footprint-only");
  bsettings.setPreviewBorder(true);
  erProv->prepare();
  const auto &erOn = erProv->getTiles();
  require(erOn.size() == 1u && erOn[0].items.size() == 1u && erOn[0].removed_items.size() == 1u,
          "(g) Toggling previewBorder->true on live Eraser provider must enable live erase");
}

void testDoomedEraseAdditiveMergeAndDeleteTiles() {
  TestFixtures fx;
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  PreviewTileOverrideProvider provider;

  const Position doomed_pos{5, 5, 7};
  auto *t_doomed = map.getOrCreateTile(doomed_pos);
  t_doomed->setGround(fx.makeItem(100));
  t_doomed->addItemDirect(fx.makeItem(202));
  t_doomed->setCreature(fx.makeCreature("Orc", doomed_pos));

  PreviewTileData doomed_pt(0, 0, 0);
  doomed_pt.addItem(202, 0, 0.0f, std::nullopt, PreviewItemRole::Doomed);
  doomed_pt.creature_name = "Orc";
  doomed_pt.creature_role = PreviewItemRole::Doomed;
  require(provider.rebuild(map, &fx.client_data, {doomed_pt}, doomed_pos, false,
                           2u, 20u, map.getRevision()), "Doomed rebuild failed");
  const TileOverrideView dv = provider.resolveOverride(5, 5, 7);
  const auto *droles = provider.findTileRoles(doomed_pos);
  require(dv.kind == TileOverrideKind::Replace && droles && dv.hide_doomed &&
              !dv.ground_translucent && !dv.ground_doomed &&
              dv.isItemDoomed(0u) && !dv.isItemTranslucent(0u) &&
              dv.creature_doomed && !dv.creature_translucent &&
              droles->has_alert_target && provider.hasAnyAlert() &&
              !provider.hasAnyPrimary(),
          "Doomed erase must hide doomed slots + flag alert while ground stays 1.0x");

  const Position merge_pos{6, 5, 7};
  auto *t_merge = map.getOrCreateTile(merge_pos);
  t_merge->setGround(fx.makeItem(100));
  t_merge->addItemDirect(fx.makeItem(201));
  PreviewTileData merge_pt(0, 0, 0), dup_rem(0, 0, 0);
  merge_pt.addItem(202, 0, 0.0f, std::nullopt, PreviewItemRole::Primary);
  require(provider.rebuild(map, &fx.client_data, {merge_pt}, merge_pos, true,
                           3u, 21u, map.getRevision()), "Additive merge failed");
  const TileOverrideView mv = provider.resolveOverride(6, 5, 7);
  const auto *mroles = provider.findTileRoles(merge_pos);
  require(mv.kind == TileOverrideKind::Replace && mv.tile && mroles &&
              mv.tile->getGround() && mv.tile->getGround()->getServerId() == 100u &&
              !mv.ground_translucent && mv.tile->getItemCount() == 2u &&
              mroles->item_roles[0] == PreviewItemRole::ContextExisting &&
              mroles->item_roles[1] == PreviewItemRole::Primary &&
              !mv.isItemTranslucent(0u) && mv.isItemTranslucent(1u),
          "Additive merge must preserve base ground+items underneath new item");
  merge_pt.addRemovedItem(201);
  dup_rem.addRemovedItem(200);
  dup_rem.use_closed_outer_silhouette = true;
  require(provider.rebuild(map, &fx.client_data, {merge_pt, dup_rem}, merge_pos,
                           true, 5u, 23u, map.getRevision()),
          "Non-snapshot + duplicate-pos removed_items rebuild failed");
  const TileOverrideView mv2 = provider.resolveOverride(6, 5, 7);
  const auto *mr2 = provider.findTileRoles(merge_pos);
  require(mv2.tile && mv2.tile->getItemCount() == 3u && mr2 &&
              mr2->has_alert_target && mr2->use_closed_outer_silhouette &&
              mv2.isItemDoomed(0u) && mv2.isItemTranslucent(1u) &&
              mv2.isItemDoomed(2u),
          "Non-snapshot & duplicate-pos removed_items/solid-contour mismatch");

  const Position del_primary{7, 5, 7}, del_neighbor{8, 5, 7}, invalid_pos{9, 5, 7};
  map.getOrCreateTile(del_primary)->setGround(fx.makeItem(100));
  map.getOrCreateTile(del_neighbor)->addItemDirect(fx.makeItem(200));
  PreviewTileData erase_primary(0, 0, 0), erase_neighbor(1, 0, 0), invalid_pt(2, 0, 0);
  erase_primary.is_erase_preview = erase_primary.is_primary_footprint = true;
  erase_neighbor.is_erase_preview = true;
  erase_neighbor.is_primary_footprint = false;
  invalid_pt.is_invalid = true;
  invalid_pt.addItem(201, 0, 0.0f, std::nullopt, PreviewItemRole::Primary);
  require(provider.rebuild(map, &fx.client_data,
                           {erase_primary, erase_neighbor, invalid_pt},
                           del_primary, false, 4u, 22u, map.getRevision()),
          "Delete + invalid rebuild failed");
  const auto *dp_r = provider.findTileRoles(del_primary),
             *dn_r = provider.findTileRoles(del_neighbor),
             *inv_r = provider.findTileRoles(invalid_pos);
  require(provider.resolveOverride(7, 5, 7).kind == TileOverrideKind::Delete &&
              !provider.findOverrideTile(7, 5, 7) && dp_r && dp_r->is_deleted &&
              dp_r->has_alert_target &&
              provider.resolveOverride(8, 5, 7).kind == TileOverrideKind::Delete &&
              dn_r && dn_r->is_deleted && !dn_r->has_alert_target &&
              provider.resolveOverride(9, 5, 7).kind == TileOverrideKind::Replace &&
              provider.resolveOverride(9, 5, 7).tint_invalid && inv_r &&
              inv_r->has_alert_target,
          "Delete + invalid placement roles mismatch");
}

void testHybridCapsAndMetadataOnlyBypass() {
  TestFixtures fx;
  ChunkedMap map;
  map.createNew(1024, 1024, 1098);
  PreviewTileOverrideProvider provider;

  PreviewTileData zone_only(0, 0, 0);
  zone_only.zone_color = 0x8038D9FFu;
  require(!provider.rebuild(map, &fx.client_data, {zone_only}, {10, 10, 7},
                            false, 1u, 30u, map.getRevision()) && !provider.isActive(),
          "Pure zone-only metadata tiles must bypass WYSIWYG overrides");

  std::vector<PreviewTileData> too_many_tiles;
  too_many_tiles.reserve(PreviewTileOverrideProvider::kMaxWysiwygTiles + 1u);
  for (size_t i = 0; i <= PreviewTileOverrideProvider::kMaxWysiwygTiles; ++i) {
    PreviewTileData t(static_cast<int>(i % 32u), static_cast<int>(i / 32u), 0);
    t.addItem(101, 0, 0.0f, std::nullopt, PreviewItemRole::Primary);
    too_many_tiles.push_back(std::move(t));
  }
  require(!provider.rebuild(map, &fx.client_data, too_many_tiles, {0, 0, 7},
                            false, 2u, 31u, map.getRevision()) && !provider.isActive(),
          "Exceeding kMaxWysiwygTiles (512) must bypass WYSIWYG overrides");

  std::vector<PreviewTileData> too_many_chunks;
  for (size_t c = 0; c <= PreviewTileOverrideProvider::kMaxWysiwygChunks; ++c) {
    PreviewTileData t(static_cast<int>(c * 32u), 0, 0);
    t.addItem(101, 0, 0.0f, std::nullopt, PreviewItemRole::Primary);
    too_many_chunks.push_back(std::move(t));
  }
  require(!provider.rebuild(map, &fx.client_data, too_many_chunks, {0, 0, 7},
                            false, 3u, 32u, map.getRevision()) && !provider.isActive(),
          "Exceeding kMaxWysiwygChunks (16) must bypass WYSIWYG overrides");
  too_many_chunks.pop_back();
  require(provider.rebuild(map, &fx.client_data, too_many_chunks, {0, 0, 7},
                           false, 4u, 32u, map.getRevision()) &&
              provider.isActive() && provider.chunkCount() == 16u &&
              provider.tileCount() == 16u,
          "Exact 16-chunk boundary must activate WYSIWYG overrides");
  std::vector<std::pair<int32_t, int32_t>> chunks;
  provider.collectOverrideChunks(0, 0, 31, 0, 7, chunks);
  require(chunks.size() == 16u, "collectOverrideChunks must return 16 chunks");
}

void testUnifiedSilhouetteMaskWithOverridesVoidRoofAndDelete() {
  TestFixtures fx;
  ChunkedMap map;
  map.createNew(128, 128, 1098);
  const Position void_pos{80, 80, 7};
  require(map.getTile(void_pos) == nullptr, "void_pos must be unallocated");
  PreviewTileData lava_pt(0, 0, 0);
  lava_pt.addItem(101, 0, 0.0f, std::nullopt, PreviewItemRole::Primary);
  PreviewTileOverrideProvider provider;
  require(provider.rebuild(map, &fx.client_data, {lava_pt}, void_pos, false, 1u,
                           40u, map.getRevision()), "Virtual void rebuild failed");

  ViewSettings vs;
  SelectionPickContext pick_ctx{.view_settings = &vs, .sprite_manager = fx.sprite_manager.get(),
                                .current_floor = 7, .zoom = 1.0f};
  auto classifyGroundAt = [](const Domain::Selection::EntityId &id, const ItemType *,
                             const Item *, const void *ud) noexcept -> SilhouetteMaskRole {
    const Position target = *static_cast<const Position *>(ud);
    return (id.position == target && id.type == Domain::Selection::EntityType::Ground)
               ? SilhouetteMaskRole::Target : SilhouetteMaskRole::Occluder;
  };
  const std::array<Position, 1> seeds{void_pos};
  UnifiedSilhouetteScratch scratch;
  UnifiedSilhouetteResult res;
  UnifiedSilhouetteInput in{
      .map = &map, .tile_override = &provider, .client_data = &fx.client_data,
      .pick_ctx = &pick_ctx, .base_origin = void_pos, .active_floor = 7,
      .front_z = 7, .back_z = 7, .disallow_downsample = true,
      .seed_tiles = seeds, .classify_fn = classifyGroundAt, .user_data = &void_pos};
  require(UnifiedSilhouetteMask::build(in, res, &scratch) &&
              res.mask.width == 32 && res.mask.height == 32 &&
              res.mask.packed_r8.size() == 1024u,
          "UnifiedSilhouetteMask must rasterize empty-void virtual chunk");
  for (uint8_t px : res.mask.packed_r8)
    require((px & 0x03u) == UnifiedMaskData::kBitVisible, "Void tile Target");

  const Position roof_pos{81, 81, 6};
  map.getOrCreateTile(roof_pos)->setGround(fx.makeItem(300));
  in.front_z = 6;
  in.back_z = 7;
  require(UnifiedSilhouetteMask::build(in, res, &scratch) &&
              res.mask.width == 32 && res.mask.height == 32,
          "Multi-floor z-1 roof occlusion build failed");
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 32; ++x)
      require((res.mask.packed_r8[static_cast<size_t>(y * 32 + x)] & 0x03u) ==
                  (x < 16 ? UnifiedMaskData::kBitOccluded : UnifiedMaskData::kBitVisible),
              "z-1 roof must occlude left half and leave right visible");
  const auto delete_roof = SingleTileOverride::makeDelete(roof_pos);
  CompositeTileOverrideProvider composite(&delete_roof, &provider);
  in.tile_override = &composite;
  require(UnifiedSilhouetteMask::build(in, res, &scratch), "Delete-over-roof");
  for (uint8_t px : res.mask.packed_r8)
    require((px & 0x03u) == UnifiedMaskData::kBitVisible, "Deleted roof");

  const Position base_pos{10, 10, 7};
  map.getOrCreateTile(base_pos)->setGround(fx.makeItem(100));
  const auto delete_base = SingleTileOverride::makeDelete(base_pos);
  const std::array<Position, 1> base_seeds{base_pos};
  UnifiedSilhouetteInput del_in = in;
  del_in.tile_override = &delete_base;
  del_in.base_origin = base_pos;
  del_in.front_z = del_in.back_z = 7;
  del_in.seed_tiles = base_seeds;
  del_in.user_data = &base_pos;
  const bool del_built = UnifiedSilhouetteMask::build(del_in, res, &scratch);
  require(!del_built ||
              std::none_of(res.mask.packed_r8.begin(), res.mask.packed_r8.end(),
                           [](uint8_t v) { return (v & 1u) != 0u; }),
          "TileOverrideKind::Delete must suppress base tile");
}

void testCreatureHudAndMissingGroundOverrideBehavior() {
  TestFixtures fx;
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(640.0f, 480.0f));
  TestCamera cam(7, 1.0f);
  ChunkedMap creature_map;
  creature_map.createNew(64, 64, 1098);
  const Position demon_pos{4, 4, 7};
  auto *t_demon = creature_map.getOrCreateTile(demon_pos);
  t_demon->setGround(fx.makeItem(100));
  t_demon->setCreature(fx.makeCreature("Demon", demon_pos));
  ViewSettings vs;
  vs.show_creatures = vs.show_creature_names = vs.show_creature_timers = true;
  vs.show_as_minimap = false;
  auto measureVerts = [&](auto &&draw_fn) -> int {
    int verts = 0;
    TestHarness::runImGuiFrame([&]() {
      ImDrawList *dl = ImGui::GetForegroundDrawList();
      const int before = dl->VtxBuffer.Size;
      draw_fn(dl);
      verts = dl->VtxBuffer.Size - before;
    });
    return verts;
  };
  CreatureHudOverlay hud_overlay;
  auto measureHudVerts = [&](const ITileOverrideProvider *ov) {
    return measureVerts([&](ImDrawList *dl) {
      hud_overlay.render(dl, cam, &creature_map, &fx.client_data, vs, 7, ov);
    });
  };
  require(measureHudVerts(nullptr) > 0, "Committed creature must draw HUD");
  const auto delete_demon = SingleTileOverride::makeDelete(demon_pos);
  require(measureHudVerts(&delete_demon) == 0, "Delete must suppress HUD");
  Tile creatureless_tile(demon_pos);
  creatureless_tile.setGround(fx.makeItem(100));
  const auto replace_no_creature =
      SingleTileOverride::makeReplace(demon_pos, std::move(creatureless_tile));
  require(measureHudVerts(&replace_no_creature) == 0, "Creatureless Replace");
  PreviewTileData void_rat_pt(0, 0, 0);
  void_rat_pt.creature_name = "Rat";
  void_rat_pt.creature_role = PreviewItemRole::Primary;
  PreviewTileOverrideProvider hud_provider;
  require(hud_provider.rebuild(creature_map, &fx.client_data, {void_rat_pt},
                               {6, 4, 7}, false, 1u, 50u,
                               creature_map.getRevision()),
          "Virtual void creature rebuild failed");
  CompositeTileOverrideProvider delete_and_rat(&delete_demon, &hud_provider);
  require(measureHudVerts(&delete_and_rat) > 0, "Void creature HUD");

  ChunkedMap mg_map;
  mg_map.createNew(64, 64, 1098);
  const Position mg_pos{4, 4, 7};
  for (Position nb : {Position{4, 3, 7}, Position{4, 5, 7}, Position{3, 4, 7},
                      Position{5, 4, 7}})
    mg_map.getOrCreateTile(nb)->setGround(fx.makeItem(100));
  mg_map.getOrCreateTile(mg_pos)->addItemDirect(fx.makeItem(202));
  MissingGroundOverlay mg_overlay;
  auto measureMgVerts = [&](const ITileOverrideProvider *ov) {
    return measureVerts([&](ImDrawList *dl) {
      mg_overlay.render(dl, cam, &mg_map, &fx.client_data, nullptr, 7, 1u, true,
                        false, ov);
    });
  };
  require(measureMgVerts(nullptr) > 0, "Groundless committed tile marker");
  PreviewTileData add_ground_pt(0, 0, 0), void_chair_pt(2, 0, 0);
  add_ground_pt.addItem(101, 0, 0.0f, std::nullopt, PreviewItemRole::Primary);
  void_chair_pt.addItem(202, 0, 0.0f, std::nullopt, PreviewItemRole::Primary);
  PreviewTileOverrideProvider mg_provider;
  require(mg_provider.rebuild(mg_map, &fx.client_data, {add_ground_pt}, mg_pos,
                              false, 1u, 60u, mg_map.getRevision()) &&
              measureMgVerts(&mg_provider) == 0,
          "Virtual ground Replace must hide missing-ground indicator");
  const auto delete_mg = SingleTileOverride::makeDelete(mg_pos);
  require(measureMgVerts(&delete_mg) == 0, "Delete must hide marker");
  require(mg_provider.rebuild(mg_map, &fx.client_data,
                              {add_ground_pt, void_chair_pt}, mg_pos, false, 2u,
                              60u, mg_map.getRevision()) &&
              measureMgVerts(&mg_provider) > 0,
          "Groundless virtual Replace in void must draw missing-ground marker");
}

void testLowZoomPreviewPreservesTilesAndOverlayPasses() {
  TestFixtures fx;
  ChunkedMap map;
  map.createNew(128, 128, 1098);
  const Position anchor{32, 32, 7};
  for (int dy = -2; dy <= 2; ++dy) {
    for (int dx = -2; dx <= 2; ++dx) {
      map.getOrCreateTile({anchor.x + dx, anchor.y + dy, 7})
          ->setGround(fx.makeItem(100));
    }
  }

  Brushes::BrushRegistry reg;
  reg.setClientDataService(&fx.client_data);
  auto grass_b = std::make_unique<Brushes::GroundBrush>("grass", 101, reg);
  auto *grass = grass_b.get();
  grass->addGroundItem(101, 10);
  reg.addBrush(std::move(grass_b));

  auto doodad_b =
      std::make_unique<Brushes::DoodadBrush>("bush", 201, reg, true);
  {
    Brushes::DoodadAlternative alt;
    alt.addSingleItem({201u, 10u, std::nullopt});
    doodad_b->addAlternative(std::move(alt));
  }
  auto *doodad = doodad_b.get();
  reg.addBrush(std::move(doodad_b));

  Services::BrushSettingsService bsettings;
  bsettings.setStandardSize(1); // 3x3
  bsettings.setBrushShape(Services::BrushShape::Square);

  AutoborderBrushPreviewProvider abProv(grass, &bsettings, &map, &reg,
                                        &fx.client_data);
  DoodadBrushPreviewProvider doodadProv(*doodad, &bsettings, &map);
  RawBrushPreviewProvider rawProv(202u, 0u, &bsettings, &map, &reg,
                                  &fx.client_data);
  ZoneBrushPreviewProvider zoneProv(0x8038D9FFu, &bsettings, false,
                                    Core::TileIndicatorType::None, nullptr,
                                    &map);

  const ViewportTileBounds fullVp{
      .min_x = 0, .min_y = 0, .max_x = 127, .max_y = 127};
  const std::array<float, 5> lowZooms{0.21f, 0.20f, 0.17f, 0.10f, 0.03f};
  for (size_t idx = 0; idx < lowZooms.size(); ++idx) {
    const float zoom = lowZooms[idx];
    const Position cursor{static_cast<int32_t>(anchor.x + idx), anchor.y, 7};
    const auto tier = Core::RenderLodPolicy::resolvePreviewTier(zoom, 9u, 1u);
    require(tier == Core::PreviewDetailTier::ViewportSpriteLod,
            "low zoom must resolve to ViewportSpriteLod");
    require(!Core::RenderLodPolicy::isSpriteSilhouetteAllowed(zoom),
            "sub-25% zoom must disable 8px silhouettes");

    const PreviewFrameContext frameCtx{
        .viewport_bounds = fullVp, .detail_tier = tier, .has_viewport = true};
    for (IPreviewProvider *prov :
         {static_cast<IPreviewProvider *>(&abProv),
          static_cast<IPreviewProvider *>(&doodadProv),
          static_cast<IPreviewProvider *>(&rawProv),
          static_cast<IPreviewProvider *>(&zoneProv)}) {
      prov->updateFrameContext(frameCtx);
      prov->updateCursorPosition(cursor);
      prov->prepareFootprint();
      prov->prepare();
      require(prov->getAnchorPosition() == cursor,
              "provider must track anchor moves at low zoom");
      require(!prov->getTiles().empty(),
              "provider must keep preview tiles at 21%/20%/17%/10%/3% zoom");
      require(prov->getFootprintMask().has_value(),
              "provider must keep GPU footprint mask intact at low zoom");
    }
    require(!abProv.getTiles()[0].items.empty(),
            "Autoborder preview must keep item sprites at low zoom");
    require(!doodadProv.getTiles()[0].items.empty(),
            "Doodad preview must keep item sprites at low zoom");
    require(!rawProv.getTiles()[0].items.empty(),
            "Raw preview must keep item sprites at low zoom");
    require(zoneProv.getTiles()[0].zone_color == 0x8038D9FFu,
            "Zone preview must keep zone color at low zoom");
  }

  // Independent session/provider zoom levels must not interfere with each other.
  RawBrushPreviewProvider highZoomRaw(202u, 0u, &bsettings, &map, &reg,
                                      &fx.client_data);
  const auto lowTier = Core::RenderLodPolicy::resolvePreviewTier(0.03f, 9u, 1u);
  const auto highTier = Core::RenderLodPolicy::resolvePreviewTier(1.0f, 9u, 1u);
  require(lowTier == Core::PreviewDetailTier::ViewportSpriteLod &&
              highTier == Core::PreviewDetailTier::FullWysiwyg,
          "independent session zoom tiers mismatch");
  rawProv.updateFrameContext(
      {.viewport_bounds = fullVp, .detail_tier = lowTier, .has_viewport = true});
  highZoomRaw.updateFrameContext(
      {.viewport_bounds = fullVp, .detail_tier = highTier, .has_viewport = true});
  rawProv.updateCursorPosition(anchor);
  highZoomRaw.updateCursorPosition(anchor);
  rawProv.prepare();
  highZoomRaw.prepare();
  require(rawProv.getAnchorPosition() == highZoomRaw.getAnchorPosition() &&
              rawProv.getTiles().size() == 9u &&
              highZoomRaw.getTiles().size() == 9u,
          "independent low/high zoom providers must both keep full 3x3 tiles");

  // Large Raw brush at 3% zoom clips to viewport instead of dropping everything.
  Services::BrushSettingsService bigSettings;
  bigSettings.setStandardSize(10); // 21x21
  bigSettings.setBrushShape(Services::BrushShape::Square);
  RawBrushPreviewProvider bigRaw(202u, 0u, &bigSettings, &map, &reg,
                                 &fx.client_data);
  const ViewportTileBounds tightVp{
      .min_x = anchor.x - 1, .min_y = anchor.y - 1,
      .max_x = anchor.x + 1, .max_y = anchor.y + 1};
  const auto bigTier = Core::RenderLodPolicy::resolvePreviewTier(
      0.03f, bigRaw.getEstimatedTileCount(), bigRaw.getEstimatedChunkCount());
  require(bigTier == Core::PreviewDetailTier::ViewportSpriteLod,
          "large brush at 3% zoom must resolve to ViewportSpriteLod");
  bigRaw.updateFrameContext(
      {.viewport_bounds = tightVp, .detail_tier = bigTier, .has_viewport = true});
  bigRaw.updateCursorPosition(anchor);
  bigRaw.prepare();
  require(!bigRaw.getTiles().empty() && bigRaw.getTiles().size() < 21u * 21u,
          "large brush at 3% zoom must clip to viewport while keeping visible tiles");

  // Verify PreviewOverlay::render() executes the erase-mask pass (previously
  // gated behind !skipSpritesForLod) at 21%/20%/17%/10%/3% zoom in both Classic
  // and Modern modes, and safely rejects non-positive/NaN/Inf zoom.
  // Keep zone_color == 0 and no special indicators so verts > 0 strictly proves
  // renderEraseMaskPass() ran without masking from renderSpecialOverlaysPass().
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(640.0f, 480.0f));
  Rendering::OverlaySpriteCache dummyCache(std::shared_ptr<IO::ISpriteSource>{});
  PreviewTileData overlayTile(0, 0, 0);
  overlayTile.addItem(101u, 0, 0.0f, std::nullopt, PreviewItemRole::Primary);
  overlayTile.is_erase_preview = true;
  overlayTile.zone_color = 0u;
  const std::vector<PreviewTileData> overlayTiles{overlayTile};

  auto measureOverlayVerts = [&](float zoom, Core::HighlightMode mode) -> int {
    int verts = 0;
    TestHarness::runImGuiFrame([&]() {
      ImDrawList *dl = ImGui::GetForegroundDrawList();
      const int before = dl->VtxBuffer.Size;
      Core::HighlightSettings hs{};
      hs.mode = mode;
      hs.modern_pulse = false;
      Presentation::PreviewOverlay overlay;
      Presentation::PreviewRenderRequest req{};
      req.drawList = dl;
      req.clientData = &fx.client_data;
      req.spriteCache = &dummyCache;
      req.tiles = &overlayTiles;
      req.anchorWorldPos = anchor;
      req.cameraPos =
          glm::vec2(static_cast<float>(anchor.x), static_cast<float>(anchor.y));
      req.viewportPos = glm::vec2(0.0f, 0.0f);
      req.viewportSize = glm::vec2(640.0f, 480.0f);
      req.zoom = zoom;
      req.style = PreviewStyle::Outline;
      req.map = &map;
      req.currentFloor = static_cast<int>(anchor.z);
      req.previewRevision = 1u;
      req.providerId = 1u;
      req.highlightSettings = &hs;
      req.detailTier = Core::RenderLodPolicy::resolvePreviewTier(zoom, 1u, 1u);
      overlay.render(req);
      verts = dl->VtxBuffer.Size - before;
    });
    return verts;
  };

  for (const Core::HighlightMode mode :
       {Core::HighlightMode::Classic, Core::HighlightMode::Modern}) {
    for (const float zoom : lowZooms) {
      require(measureOverlayVerts(zoom, mode) > 0,
              "PreviewOverlay must keep erase/overlay passes active at low zoom");
    }
    for (const float badZoom :
         {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(),
          std::numeric_limits<float>::infinity()}) {
      require(measureOverlayVerts(badZoom, mode) == 0,
              "PreviewOverlay must reject non-positive/NaN/Inf zoom safely");
    }
  }
}

} // namespace

TME_TEST_MAIN(WysiwygPreviewTests) {
  try {
    testSnapshotTileAndTranslucentVsSolid();
    testAutoborderDoomedGhostsAndAlignedMorphs();
    testDoomedEraseAdditiveMergeAndDeleteTiles();
    testHybridCapsAndMetadataOnlyBypass();
    testUnifiedSilhouetteMaskWithOverridesVoidRoofAndDelete();
    testCreatureHudAndMissingGroundOverrideBehavior();
    testLowZoomPreviewPreservesTilesAndOverlayPasses();
    std::cout << "WysiwygPreviewTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "WysiwygPreviewTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
