#include "Rendering/Selection/MagicWandPreviewContour.h"
#include "Rendering/Selection/MagicWandSelector.h"
#include "Rendering/Selection/MagicWandTargetResolver.h"
#include "Rendering/Selection/PixelPerfectSelectionStrategy.h"
#include "Rendering/Selection/SmartSelectionStrategy.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/DoodadAlternative.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Tile.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <cstdint>
#include <glm/glm.hpp>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <unordered_map>

namespace {

using namespace MapEditor;
using Rendering::MagicWandPreviewCache;
using Rendering::MagicWandPreviewContour;
using Rendering::MagicWandSelector;
using Rendering::MagicWandTargetKind;
using Rendering::MagicWandTargetResolver;
using Rendering::PixelPerfectSelectionStrategy;
using Rendering::SelectionPickContext;
using Rendering::SmartSelectionStrategy;
using Brushes::BrushRegistry;
using Brushes::DoodadAlternative;
using Brushes::DoodadBrush;
using Brushes::GroundBrush;
using Brushes::WallAlign;
using Brushes::WallBrush;
using Brushes::WallDecorationBrush;
using Domain::ChunkedMap;
using Domain::Item;
using Domain::ItemDefinition;
using Domain::ItemFlag;
using Domain::ItemGroup;
using Domain::MagicWandMode;
using Domain::Position;
using Domain::Selection::SelectionEntry;
using Domain::SelectionSettings;
using IO::DecodedSprite;
using IO::ISpriteSource;
using Services::ClientDataService;
using Services::Selection::SelectionService;
using Services::Selection::UnifiedMaskData;
using Services::SpriteManager;
using Services::ViewSettings;

void require(bool cond, const char *msg) {
  if (!cond) throw std::runtime_error(msg);
}

[[nodiscard]] uint8_t sampleMaskAtWorldPx(const UnifiedMaskData &m, int wx,
                                          int wy) noexcept {
  if (!m.isValid() || m.step <= 0) return 0u;
  const int dx = wx - m.min_x;
  const int dy = wy - m.min_y;
  if (dx < 0 || dy < 0) return 0u;
  return m.at(dx / m.step, dy / m.step);
}

void countMaskCells(const UnifiedMaskData &m, size_t &vis,
                    size_t &occ) noexcept {
  vis = 0;
  occ = 0;
  for (const uint8_t b : m.packed_r8) {
    if ((b & UnifiedMaskData::kBitVisible) != 0u) ++vis;
    if ((b & UnifiedMaskData::kBitOccluded) != 0u) ++occ;
  }
}

class SyntheticSpriteSource final : public ISpriteSource {
public:
  mutable size_t decode_calls = 0;

  void addSolid(uint32_t id, uint16_t w, uint16_t h) {
    addRect(id, w, h, 0, 0, w, h);
  }

  void addRect(uint32_t id, uint16_t w, uint16_t h, int x0, int y0, int x1, int y1) {
    DecodedSprite sp; sp.width = w; sp.height = h;
    sp.rgba_data.assign(static_cast<size_t>(w) * h * 4u, 0u);
    for (int y = y0; y < y1; ++y) {
      for (int x = x0; x < x1; ++x) {
        if (x >= 0 && x < w && y >= 0 && y < h) {
          const size_t idx = (static_cast<size_t>(y) * w + x) * 4u;
          sp.rgba_data[idx + 0] = sp.rgba_data[idx + 1] = sp.rgba_data[idx + 2] = sp.rgba_data[idx + 3] = 255u;
        }
      }
    }
    sprites_[id] = std::move(sp);
  }
  uint32_t getSpriteCount() const override { return static_cast<uint32_t>(sprites_.size()); }
  uint32_t getSignature() const override { return 1u; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t sprite_id) const override {
    auto it = sprites_.find(sprite_id);
    return (it == sprites_.end()) ? std::pair<uint16_t, uint16_t>{32u, 32u}
                                  : std::pair<uint16_t, uint16_t>{it->second.width, it->second.height};
  }
  std::optional<DecodedSprite> loadDecodedSprite(uint32_t sprite_id) override {
    ++decode_calls; auto it = sprites_.find(sprite_id);
    if (it == sprites_.end()) return std::nullopt;
    return it->second;
  }

private:
  std::unordered_map<uint32_t, DecodedSprite> sprites_;
};

std::unique_ptr<Item> makeTyped(uint16_t id, const Domain::ItemType *t) {
  auto it = std::make_unique<Item>(id);
  it->setType(t);
  return it;
}

void testHangableWallCandleOffsetAndSilhouettes() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->addSolid(5001, 32, 32);                 // stone wall
  src->addRect(5002, 32, 32, 10, 4, 18, 16);   // candle frame 0
  src->addSolid(5003, 32, 32);                 // candle frame 1 (kept uncached)

  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(5001), "wall mask preload failed");
  require(sm.ensureAlphaMaskLoaded(5002), "candle frame 0 mask preload failed");

  ClientDataService cd;
  ItemDefinition wall_def;
  wall_def.server_id = 1050; wall_def.client_id = 1295; wall_def.name = "stone wall";
  wall_def.flags = ItemFlag::AlwaysOnBottom | ItemFlag::HookEast |
                   ItemFlag::Unpassable | ItemFlag::BlockMissiles;
  wall_def.always_on_top_order = 2; wall_def.sprite_ids = {5001};

  ItemDefinition candle_def;
  candle_def.server_id = 3944; candle_def.client_id = 2941; candle_def.name = "lit torch bearer";
  candle_def.flags = ItemFlag::IsHangable; candle_def.draw_offset_x = 8; candle_def.draw_offset_y = 8;
  candle_def.frames = 2; candle_def.sprite_ids = {5002, 5003};
  cd.getMutableItemDefinitionStore().setItems({wall_def, candle_def});

  BrushRegistry registry;
  auto wall_brush = std::make_unique<WallBrush>("stone wall", 1050, registry);
  wall_brush->addWallItem(WallAlign::Horizontal, 1050, 10);
  registry.addBrush(std::move(wall_brush));

  auto candle_brush =
      std::make_unique<DoodadBrush>("wall candle - lit", 3944, registry, true);
  DoodadAlternative alt;
  alt.addSingleItem({3944, 1, 1});
  candle_brush->addAlternative(std::move(alt));
  registry.addBrush(std::move(candle_brush));

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  const Position pos{10, 10, 7};
  auto *tile = map.getOrCreateTile(pos);
  // Intentionally store candle BEFORE wall (raw OTBM order) to test layer priority.
  tile->addItemDirect(makeTyped(3944, cd.getItemTypeByServerId(3944)));
  tile->addItemDirect(makeTyped(1050, cd.getItemTypeByServerId(1050)));

  SelectionSettings sel_settings;
  ViewSettings vs; vs.animate_items = true;
  SelectionPickContext ctx{};
  ctx.sprite_manager = &sm; ctx.selection_settings = &sel_settings; ctx.view_settings = &vs;
  ctx.current_floor = 7; ctx.zoom = 1.0f; ctx.allow_lazy_decode = false;

  PixelPerfectSelectionStrategy pp(&cd);
  // Frame 0 candle opaque rect is [2..10, -4..8] in tile-local coords.
  const size_t decodes_before = src->decode_calls;
  const SelectionEntry hit_margin = pp.selectAt(&map, pos, {0.5f, 0.5f}, ctx);
  require(hit_margin.isValid() && hit_margin.item_id == 3944,
          "Hangable Chebyshev r=2 must hit candle 2px outside opaque box");

  const SelectionEntry hit_wall = pp.selectAt(&map, pos, {25.0f, 25.0f}, ctx);
  require(hit_wall.isValid() && hit_wall.item_id == 1050,
          "Far corner on wall tile must still hit stone wall");

  // Frame 1 (5003) is uncached; 0-I/O preview must fall back to cached frame 0.
  SelectionPickContext f1_ctx = ctx;
  f1_ctx.anim_time_ms = 500;
  const SelectionEntry hit_f1 = pp.selectAt(&map, pos, {5.0f, 0.5f}, f1_ctx);
  require(src->decode_calls == decodes_before,
          "0-I/O frame-0 fallback must not decode sprites");
  require(hit_f1.isValid() && hit_f1.item_id == 3944,
          "Uncached animation frame must fall back to cached frame 0");

  // SmartSelectionStrategy and MagicWandTargetResolver fallback must prefer Common over OnBottom.
  SmartSelectionStrategy smart(&cd);
  const SelectionEntry smart_hit = smart.selectAt(&map, pos, {0.0f, 0.0f}, ctx);
  require(smart_hit.isValid() && smart_hit.item_id == 3944,
          "SmartSelectionStrategy must prefer Common candle over OnBottom wall");
  const auto fallback_target = MagicWandTargetResolver::resolve(
      map, SelectionEntry::invalid(), pos, &registry, &cd, true, true);
  require(fallback_target.kind == MagicWandTargetKind::DoodadBrush &&
              fallback_target.item_id == 3944,
          "MagicWandTargetResolver fallback must prefer Common candle over OnBottom wall");

  // Preview must build tight shifted GPU UnifiedMaskData matching draw_offset (8, 8).
  MagicWandPreviewCache cache;
  const MagicWandSelector::ViewportTileBounds vp{0, 0, 20, 20};
  MagicWandSelector::computePreview(&map, pp, pos, {5.0f, 0.5f}, ctx,
                                    MagicWandMode::Viewport, vp, false,
                                    &registry, &cd, false, cache);
  require(cache.preview.valid && cache.preview.use_sprite_silhouettes &&
              cache.preview.unified_mask.isValid(),
          "Candle Magic Wand preview must build GPU UnifiedMaskData");
  const auto &m = cache.preview.unified_mask;
  size_t vis = 0;
  size_t occ = 0;
  countMaskCells(m, vis, occ);
  require(m.origin == pos && m.step == 1,
          "Candle UnifiedMaskData must anchor at tile origin with step 1");
  require(m.min_local_px == glm::vec2(2.0f, -4.0f) &&
              m.max_local_px == glm::vec2(10.0f, 8.0f),
          "Candle UnifiedMaskData must match shifted opaque bounds [2..10, -4..8]");
  require(vis == 96u && occ == 0u,
          "Candle 8x12 opaque rect must rasterize 96 visible / 0 occluded texels");
  require((sampleMaskAtWorldPx(m, 2, -4) &
           (UnifiedMaskData::kBitVisible | UnifiedMaskData::kBitEdgeTop |
            UnifiedMaskData::kBitEdgeLeft)) ==
              (UnifiedMaskData::kBitVisible | UnifiedMaskData::kBitEdgeTop |
               UnifiedMaskData::kBitEdgeLeft),
          "Candle top-left negative-Y corner must emit visible + top + left edge bits");
  require((sampleMaskAtWorldPx(m, 9, 7) &
           (UnifiedMaskData::kBitVisible | UnifiedMaskData::kBitEdgeBot |
            UnifiedMaskData::kBitEdgeRight)) ==
              (UnifiedMaskData::kBitVisible | UnifiedMaskData::kBitEdgeBot |
               UnifiedMaskData::kBitEdgeRight),
          "Candle bottom-right corner must emit visible + bot + right edge bits");
  require((sampleMaskAtWorldPx(m, 5, 2) & UnifiedMaskData::kEdgeMask) == 0u &&
              (sampleMaskAtWorldPx(m, 5, 2) & UnifiedMaskData::kBitVisible) != 0u,
          "Candle interior texel must be visible with zero edge bits");
}

void testAdjacentBushesOccludedSilhouettesAndStepInvalidation() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->addRect(6001, 32, 32, 6, 6, 26, 26);
  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(6001), "bush mask preload failed");

  ClientDataService cd;
  ItemDefinition bush_def;
  bush_def.server_id = 2767; bush_def.client_id = 2767; bush_def.name = "bush"; bush_def.sprite_ids = {6001};
  cd.getMutableItemDefinitionStore().setItems({bush_def});

  BrushRegistry registry;
  auto bushes = std::make_unique<DoodadBrush>("bushes", 2767, registry, true);
  DoodadAlternative alt; alt.addSingleItem({2767, 1, 1}); bushes->addAlternative(std::move(alt));
  registry.addBrush(std::move(bushes));

  ChunkedMap map; map.createNew(32, 32, 1098);
  map.getOrCreateTile({10, 10, 7})->addItem(makeTyped(2767, cd.getItemTypeByServerId(2767)));
  map.getOrCreateTile({10, 11, 7})->addItem(makeTyped(2767, cd.getItemTypeByServerId(2767)));

  SelectionSettings sel_settings;
  SelectionPickContext ctx{}; ctx.sprite_manager = &sm; ctx.selection_settings = &sel_settings;
  ctx.current_floor = 7; ctx.zoom = 1.0f;

  SmartSelectionStrategy smart(&cd);
  MagicWandPreviewCache cache;
  const MagicWandSelector::ViewportTileBounds vp{0, 0, 20, 20};
  MagicWandSelector::computePreview(&map, smart, {10, 10, 7}, {16.0f, 16.0f},
                                    ctx, MagicWandMode::Neighbour, vp, false,
                                    &registry, &cd, false, cache);
  require(cache.preview.use_sprite_silhouettes &&
              cache.preview.unified_mask.isValid(),
          "Adjacent bushes must merge into 1 unified GPU mask");
  const uint64_t rev_step1 = cache.preview.revision;
  const auto &bush_m = cache.preview.unified_mask;
  size_t bush_vis = 0;
  size_t bush_occ = 0;
  countMaskCells(bush_m, bush_vis, bush_occ);
  require(bush_vis == 800u && bush_occ == 0u,
          "Two 20x20 bushes must rasterize 800 visible / 0 occluded texels");
  require(bush_m.min_local_px.x == 6.0f && bush_m.max_local_px.x == 26.0f &&
              bush_m.min_local_px.y == 6.0f && bush_m.max_local_px.y == 58.0f,
          "Unified bushes mask bounds must be tight [6..26, 6..58]");
  require(sampleMaskAtWorldPx(bush_m, 15, 30) == 0u,
          "Transparent gap between adjacent bushes must remain 0 in packed_r8");

  // Zooming within step==1 range must reuse cache; crossing step threshold must invalidate.
  ctx.zoom = 0.75f;
  MagicWandSelector::computePreview(&map, smart, {10, 10, 7}, {16.0f, 16.0f},
                                    ctx, MagicWandMode::Neighbour, vp, false,
                                    &registry, &cd, false, cache);
  require(cache.preview.revision == rev_step1,
          "Zoom change keeping mask_step==1 must hit MagicWandPreviewCache");

  ctx.zoom = 0.25f;
  MagicWandSelector::computePreview(&map, smart, {10, 10, 7}, {16.0f, 16.0f},
                                    ctx, MagicWandMode::Neighbour, vp, false,
                                    &registry, &cd, false, cache);
  require(cache.preview.revision != rev_step1 &&
              cache.preview.unified_mask.isValid() &&
              cache.preview.unified_mask.step == 2,
          "Crossing downsample zoom threshold must rebuild GPU mask at step 2");
}

void testMountainGroundBrushUnifiedSilhouetteAndOcclusion() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->addSolid(8001, 32, 32);               // grass
  src->addSolid(8002, 32, 32);               // mountain ground
  src->addRect(8003, 32, 32, 0, 0, 16, 32);  // mountain border left-half overhang
  src->addRect(8004, 32, 32, 4, 0, 28, 24);  // foreground bush
  SpriteManager sm(src);
  for (uint32_t sid : {8001u, 8002u, 8003u, 8004u}) {
    require(sm.ensureAlphaMaskLoaded(sid), "mountain mask preload failed");
  }

  ClientDataService cd;
  ItemDefinition grass_def;
  grass_def.server_id = 4526; grass_def.client_id = 4526; grass_def.name = "grass";
  grass_def.group = ItemGroup::Ground; grass_def.sprite_ids = {8001};

  ItemDefinition mtn_def;
  mtn_def.server_id = 4405; mtn_def.client_id = 4405; mtn_def.name = "mountain";
  mtn_def.group = ItemGroup::Ground; mtn_def.sprite_ids = {8002};

  ItemDefinition border_def;
  border_def.server_id = 4468; border_def.client_id = 4468; border_def.name = "mountain border";
  border_def.flags = ItemFlag::AlwaysOnBottom; border_def.always_on_top_order = 1;
  border_def.draw_offset_x = 8; border_def.draw_offset_y = 8; border_def.sprite_ids = {8003};

  ItemDefinition bush_def;
  bush_def.server_id = 2767; bush_def.client_id = 2767; bush_def.name = "bush";
  bush_def.draw_offset_y = 12; bush_def.sprite_ids = {8004};
  cd.getMutableItemDefinitionStore().setItems({grass_def, mtn_def, border_def, bush_def});

  BrushRegistry registry;
  auto grass = std::make_unique<GroundBrush>("grass", 4526, registry);
  grass->addGroundItem(4526, 10);
  registry.addBrush(std::move(grass));

  auto mountain = std::make_unique<GroundBrush>("mountain", 4405, registry);
  mountain->addGroundItem(4405, 10);
  Brushes::GroundBrush::BorderRule rule;
  rule.targetNone = true; rule.outer = true;
  rule.block.addItem(Brushes::EdgeType::W, 4468, 10);
  mountain->addBorderRule(rule);
  registry.addBrush(std::move(mountain));

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  auto *t_left = map.getOrCreateTile({9, 10, 7});
  t_left->setGround(makeTyped(4526, cd.getItemTypeByServerId(4526)));
  t_left->addItem(makeTyped(4468, cd.getItemTypeByServerId(4468)));
  auto *t_mid = map.getOrCreateTile({10, 10, 7});
  t_mid->setGround(makeTyped(4405, cd.getItemTypeByServerId(4405)));
  t_mid->addItem(makeTyped(4468, cd.getItemTypeByServerId(4468)));
  map.getOrCreateTile({11, 10, 7})->setGround(makeTyped(4405, cd.getItemTypeByServerId(4405)));
  auto *t_front = map.getOrCreateTile({10, 11, 7});
  t_front->setGround(makeTyped(4526, cd.getItemTypeByServerId(4526)));
  t_front->addItem(makeTyped(2767, cd.getItemTypeByServerId(2767)));

  SelectionSettings sel_settings;
  SelectionPickContext ctx{}; ctx.sprite_manager = &sm; ctx.selection_settings = &sel_settings;
  ctx.current_floor = 7; ctx.zoom = 1.0f; ctx.allow_lazy_decode = false;

  PixelPerfectSelectionStrategy pp(&cd);
  MagicWandPreviewCache cache;
  MagicWandSelector::computePreview(&map, pp, {10, 10, 7}, {20.0f, 10.0f}, ctx,
                                    MagicWandMode::Viewport, {0, 0, 20, 20},
                                    false, &registry, &cd, false, cache);
  require(cache.preview.valid && cache.preview.use_sprite_silhouettes &&
              cache.preview.unified_mask.isValid(),
          "Mountain GroundBrush must build one unified GPU mask");
  const auto &m = cache.preview.unified_mask;
  require(m.origin == Position(10, 10, 7), "Unified mask must anchor at origin");
  require(m.min_local_px.x < -32.0f,
          "Unified mountain mask must include left border overhang (x < -32)");
  require((sampleMaskAtWorldPx(m, 31, 10) & UnifiedMaskData::kBitVisible) != 0u &&
              (sampleMaskAtWorldPx(m, 32, 10) & UnifiedMaskData::kBitVisible) != 0u &&
              (sampleMaskAtWorldPx(m, 31, 10) & UnifiedMaskData::kBitEdgeRight) == 0u &&
              (sampleMaskAtWorldPx(m, 32, 10) & UnifiedMaskData::kBitEdgeLeft) == 0u,
          "Unified mountain mask must not emit internal seam edge bits at x=32");
  require((sampleMaskAtWorldPx(m, 16, 25) & UnifiedMaskData::kBitOccluded) != 0u &&
              (sampleMaskAtWorldPx(m, 16, 25) & UnifiedMaskData::kBitVisible) == 0u,
          "Foreground bush must mark overlapped mountain pixels kBitOccluded");
  require((sampleMaskAtWorldPx(m, 16, 19) & UnifiedMaskData::kBitVisible) != 0u &&
              (sampleMaskAtWorldPx(m, 16, 19) & UnifiedMaskData::kBitEdgeBot) == 0u,
          "Occlusion seam at y=20 must stay open (no kBitEdgeBot against kBitOccluded)");
  for (int y = 1; y < 31; ++y) {
    for (int x = -23; x <= -9; ++x) {
      require(sampleMaskAtWorldPx(m, x, y) == 0u,
              "Transparent right half of border tile must be 0 in packed_r8");
    }
  }
}

void testLodScatteredAndLargeCaps() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->addSolid(7001, 32, 32);
  src->addRect(7002, 32, 32, 8, 8, 24, 24);
  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(7001) && sm.ensureAlphaMaskLoaded(7002),
          "mask preload failed");

  ClientDataService cd;
  ItemDefinition grass_def;
  grass_def.server_id = 4526; grass_def.client_id = 4526; grass_def.name = "grass";
  grass_def.group = ItemGroup::Ground; grass_def.sprite_ids = {7001};

  ItemDefinition shrub_def;
  shrub_def.server_id = 2768; shrub_def.client_id = 2768; shrub_def.name = "shrub";
  shrub_def.sprite_ids = {7002};
  cd.getMutableItemDefinitionStore().setItems({grass_def, shrub_def});

  BrushRegistry registry;
  auto grass = std::make_unique<GroundBrush>("grass", 4526, registry);
  grass->addGroundItem(4526, 10);
  registry.addBrush(std::move(grass));

  auto shrub = std::make_unique<DoodadBrush>("shrub", 2768, registry, true);
  DoodadAlternative alt;
  alt.addSingleItem({2768, 1, 1});
  shrub->addAlternative(std::move(alt));
  registry.addBrush(std::move(shrub));

  ChunkedMap map;
  map.createNew(96, 64, 1098);
  // Wide ground strip: 55 * 32 = 1760px (> kMaxUnifiedMaskDim = 1600).
  for (int x = 0; x < 55; ++x) {
    map.getOrCreateTile({x, 2, 7})->setGround(makeTyped(4526, cd.getItemTypeByServerId(4526)));
  }
  // 2 scattered shrubs spanning 61 * 32 = 1952px (> 1600px).
  map.getOrCreateTile({0, 10, 7})->addItem(makeTyped(2768, cd.getItemTypeByServerId(2768)));
  map.getOrCreateTile({60, 10, 7})->addItem(makeTyped(2768, cd.getItemTypeByServerId(2768)));

  SelectionPickContext ctx{}; ctx.sprite_manager = &sm;
  ctx.current_floor = 7; ctx.zoom = 1.0f;
  SmartSelectionStrategy smart(&cd);
  MagicWandPreviewCache cache;
  const MagicWandSelector::ViewportTileBounds vp{0, 0, 70, 50};
  auto checkUnified = [&](const char *msg) {
    size_t vis = 0;
    size_t occ = 0;
    countMaskCells(cache.preview.unified_mask, vis, occ);
    require(cache.preview.use_sprite_silhouettes &&
                cache.preview.unified_mask.isValid() && vis > 0u,
            msg);
  };
  MagicWandSelector::computePreview(&map, smart, {2, 2, 7}, {16, 16}, ctx,
      MagicWandMode::Viewport, vp, false, &registry, &cd, false, cache);
  checkUnified("GroundBrush > 1600px must build downsampled unified GPU mask");
  for (float far_zoom : {0.2f, 0.05f}) {
    SelectionPickContext zctx = ctx; zctx.zoom = far_zoom;
    MagicWandSelector::computePreview(&map, smart, {0, 10, 7}, {16, 16}, zctx,
        MagicWandMode::Viewport, {0, 10, 0, 10}, false, &registry, &cd, false, cache);
    checkUnified("Far zoom single doodad preview must keep GPU silhouette mask");
    require(cache.preview.unified_mask.step ==
                MagicWandPreviewContour::computeMaskStep(far_zoom),
            "Far zoom single doodad mask step must match computeMaskStep");
    MagicWandSelector::computePreview(&map, smart, {2, 2, 7}, {16, 16}, zctx,
        MagicWandMode::Viewport, vp, false, &registry, &cd, false, cache);
    checkUnified("Far zoom wide GroundBrush preview must keep unified GPU mask");
  }
  MagicWandSelector::computePreview(&map, smart, {0, 10, 7}, {16, 16}, ctx,
      MagicWandMode::Viewport, vp, false, &registry, &cd, false, cache);
  checkUnified("Scattered doodads > 1600px must build unified GPU mask");
  require(cache.preview.unified_mask.max_local_px.x -
                  cache.preview.unified_mask.min_local_px.x >
              1900.0f,
          "Scattered doodads unified GPU mask must span both distant shrubs");
  int placed = 2;
  for (int y = 12; y < 32 && placed < 514; ++y)
    for (int x = 0; x < 30 && placed < 514; ++x, ++placed)
      map.getOrCreateTile({x, y, 7})->addItem(makeTyped(2768, cd.getItemTypeByServerId(2768)));
  cache.clear();
  MagicWandSelector::computePreview(&map, smart, {0, 10, 7}, {16, 16}, ctx,
      MagicWandMode::Viewport, vp, false, &registry, &cd, false, cache);
  require(cache.preview.entries.size() > MagicWandPreviewContour::kMaxPerEntitySilhouettes,
          "Expected > 512 scattered entries");
  checkUnified("More than 512 scattered entries must build unified GPU mask");
}

void testWallDecorationBrushTargetResolution() {
  ClientDataService cd;
  ItemDefinition wall_def;
  wall_def.server_id = 1050; wall_def.client_id = 1295; wall_def.name = "stone wall";
  wall_def.flags = ItemFlag::AlwaysOnBottom | ItemFlag::Unpassable | ItemFlag::BlockMissiles;
  wall_def.always_on_top_order = 2;
  ItemDefinition deco_def;
  deco_def.server_id = 1933; deco_def.client_id = 1933; deco_def.name = "mossy wall";
  cd.getMutableItemDefinitionStore().setItems({wall_def, deco_def});

  BrushRegistry registry;
  auto wall_brush = std::make_unique<WallBrush>("stone wall", 1050, registry);
  wall_brush->addWallItem(WallAlign::Horizontal, 1050, 10); registry.addBrush(std::move(wall_brush));
  auto deco_brush = std::make_unique<WallDecorationBrush>("mossy wall", 1933, registry);
  deco_brush->addWallItem(WallAlign::Horizontal, 1933, 10); registry.addBrush(std::move(deco_brush));

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  auto *t1 = map.getOrCreateTile({5, 5, 7});
  t1->addItem(makeTyped(1050, cd.getItemTypeByServerId(1050)));
  t1->addItem(makeTyped(1933, cd.getItemTypeByServerId(1933)));
  auto *t2 = map.getOrCreateTile({6, 5, 7});
  t2->addItem(makeTyped(1050, cd.getItemTypeByServerId(1050)));

  SelectionService sel;
  SmartSelectionStrategy smart(&cd);
  SelectionPickContext ctx{};
  const size_t n = MagicWandSelector::select(
      &map, sel, smart, {5, 5, 7}, {16, 16}, ctx, MagicWandMode::Viewport,
      {0, 0, 20, 20}, false, &registry, &cd, false);
  require(n == 1u && sel.size() == 1u && sel.isItemSelected({5, 5, 7}, 1),
          "WallDecorationBrush must select only decoration item, not walls");
}

} // namespace

TME_TEST_MAIN(MagicWandSilhouetteTests) {
  try {
    testHangableWallCandleOffsetAndSilhouettes();
    testAdjacentBushesOccludedSilhouettesAndStepInvalidation();
    testMountainGroundBrushUnifiedSilhouetteAndOcclusion();
    testLodScatteredAndLargeCaps();
    testWallDecorationBrushTargetResolution();
    std::cout << "MagicWandSilhouetteTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "MagicWandSilhouetteTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
