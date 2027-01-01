#include "Rendering/Selection/HoverContourOcclusion.h"
#include "Rendering/Selection/SmartSelectionStrategy.h"
#include "Rendering/Selection/TaggedPartsSilhouetteBuilder.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Tile.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include "Rendering/Sprites/SpriteVisualSignatureCache.h"
#include "Services/ClientDataService.h"
#include "Tests/TestEntry.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <iostream>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

namespace {

using MapEditor::Rendering::SpriteAlphaMaskCache;

void require(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

std::vector<uint8_t> makeRgba(uint16_t w, uint16_t h, uint8_t alpha = 0) {
  std::vector<uint8_t> buf(static_cast<size_t>(w) * h * 4u, 0u);
  for (size_t i = 3; i < buf.size(); i += 4) {
    buf[i] = alpha;
  }
  return buf;
}

void setPixelAlpha(std::vector<uint8_t> &buf, uint16_t w, uint16_t x,
                   uint16_t y, uint8_t alpha) {
  const size_t idx = (static_cast<size_t>(y) * w + x) * 4u;
  buf[idx + 0] = 255u;
  buf[idx + 1] = 255u;
  buf[idx + 2] = 255u;
  buf[idx + 3] = alpha;
}

void testDefaultAlphaThresholdAndFringeFiltering() {
  SpriteAlphaMaskCache cache;

  // Sprite with opaque core (255) + fringe pixels (32, 33, 15)
  auto rgba = makeRgba(32, 32, 0);
  setPixelAlpha(rgba, 32, 10, 10, 255);
  setPixelAlpha(rgba, 32, 11, 10, 33); // just above kAlphaThreshold (32)
  setPixelAlpha(rgba, 32, 12, 10, 32); // equal to threshold -> transparent
  setPixelAlpha(rgba, 32, 13, 10, 15); // shadow fringe -> transparent

  cache.storeFromRgba(42, 32, 32, rgba);
  require(cache.hasMask(42), "sprite 42 should be cached");
  require(cache.size() == 1, "expected size == 1");
  const auto dims = cache.getDimensions(42);
  require(dims.first == 32 && dims.second == 32, "dimensions should be 32x32");

  require(cache.isPixelOpaque(42, 10, 10), "alpha 255 must be opaque");
  require(cache.isPixelOpaque(42, 11, 10), "alpha 33 must be opaque (> 32)");
  require(!cache.isPixelOpaque(42, 12, 10), "alpha 32 must be transparent");
  require(!cache.isPixelOpaque(42, 13, 10), "alpha 15 must be transparent");
  require(!cache.isPixelOpaque(42, 0, 0), "alpha 0 must be transparent");

  // Out-of-bounds queries must safely return false
  require(!cache.isPixelOpaque(42, -1, 10), "negative x must return false");
  require(!cache.isPixelOpaque(42, 10, -1), "negative y must return false");
  require(!cache.isPixelOpaque(42, 32, 10), "x >= w must return false");
  require(!cache.isPixelOpaque(42, 10, 32), "y >= h must return false");
  require(!cache.hasMask(999) && !cache.isPixelOpaque(999, 0, 0),
          "uncached sprite must return false");
}

void testTranslucentFallbackThreshold() {
  SpriteAlphaMaskCache cache;

  // Max alpha <= 32 triggers fallback threshold > 2 (kTranslucentAlphaThreshold)
  auto rgba = makeRgba(32, 32, 0);
  setPixelAlpha(rgba, 32, 5, 5, 32); // max_alpha == 32 -> triggers fallback
  setPixelAlpha(rgba, 32, 6, 5, 10);
  setPixelAlpha(rgba, 32, 7, 5, 3); // just above 2 -> opaque
  setPixelAlpha(rgba, 32, 8, 5, 2); // equal to 2 -> transparent

  cache.storeFromRgba(77, 32, 32, rgba);
  require(cache.hasMask(77), "translucent sprite should be cached");
  require(cache.isPixelOpaque(77, 5, 5), "alpha 32 opaque under fallback");
  require(cache.isPixelOpaque(77, 6, 5), "alpha 10 opaque under fallback");
  require(cache.isPixelOpaque(77, 7, 5), "alpha 3 opaque under fallback (> 2)");
  require(!cache.isPixelOpaque(77, 8, 5), "alpha 2 transparent under fallback");
  require(!cache.isPixelOpaque(77, 0, 0), "alpha 0 transparent under fallback");
}

void testEmptySpriteZeroSlabWords() {
  SpriteAlphaMaskCache cache;

  // All pixels have alpha <= 2 -> empty flag, zero slab words allocated
  auto empty_rgba = makeRgba(32, 32, 2);
  cache.storeFromRgba(10, 32, 32, empty_rgba);

  require(cache.hasMask(10), "empty sprite must still register as present");
  require(cache.size() == 1, "empty sprite counts in size()");
  require(!cache.isPixelOpaque(10, 16, 16), "empty sprite pixels are false");
  require(!cache.isPixelOpaqueInRadius(10, 16, 16, 4),
          "empty sprite radius check must be false");
  const auto dims = cache.getDimensions(10);
  require(dims.first == 32 && dims.second == 32,
          "empty sprite must retain dimensions");

  // Sprite ID 0 or zero dimensions or truncated buffer are no-ops
  cache.storeFromRgba(0, 32, 32, empty_rgba);
  cache.storeFromRgba(11, 0, 32, empty_rgba);
  std::vector<uint8_t> tiny(16, 255);
  cache.storeFromRgba(12, 32, 32, tiny);
  require(!cache.hasMask(0) && !cache.hasMask(11) && !cache.hasMask(12),
          "invalid inputs must not be cached");
}

void testNonStandardDimensions() {
  SpriteAlphaMaskCache cache;

  // 64x64 sprite
  auto rgba64 = makeRgba(64, 64, 0);
  setPixelAlpha(rgba64, 64, 63, 63, 255);
  setPixelAlpha(rgba64, 64, 0, 63, 200);
  cache.storeFromRgba(100, 64, 64, rgba64);
  require(cache.getDimensions(100) == std::pair<uint16_t, uint16_t>(64, 64),
          "64x64 dimensions mismatch");
  require(cache.isPixelOpaque(100, 63, 63), "64x64 bottom-right opaque");
  require(cache.isPixelOpaque(100, 0, 63), "64x64 bottom-left opaque");
  require(!cache.isPixelOpaque(100, 32, 32), "64x64 center transparent");

  // 64x32 rectangular sprite
  auto rgba64x32 = makeRgba(64, 32, 0);
  setPixelAlpha(rgba64x32, 64, 60, 31, 255);
  cache.storeFromRgba(101, 64, 32, rgba64x32);
  require(cache.getDimensions(101) == std::pair<uint16_t, uint16_t>(64, 32),
          "64x32 dimensions mismatch");
  require(cache.isPixelOpaque(101, 60, 31), "64x32 pixel opaque");
  require(!cache.isPixelOpaque(101, 60, 32), "64x32 out-of-bounds y");

  // Odd 17x13 dimensions (non-multiple of 64 bits)
  auto rgbaOdd = makeRgba(17, 13, 0);
  setPixelAlpha(rgbaOdd, 17, 16, 12, 255);
  cache.storeFromRgba(102, 17, 13, rgbaOdd);
  require(cache.getDimensions(102) == std::pair<uint16_t, uint16_t>(17, 13),
          "17x13 dimensions mismatch");
  require(cache.isPixelOpaque(102, 16, 12), "17x13 last pixel opaque");
  require(!cache.isPixelOpaque(102, 15, 12), "17x13 neighbor transparent");
}

void testSparseHighIds() {
  SpriteAlphaMaskCache cache;

  require(SpriteAlphaMaskCache::kDirectLookupLimit == 524288u,
          "kDirectLookupLimit should be 524288");
  const uint32_t sparse_boundary = SpriteAlphaMaskCache::kDirectLookupLimit;
  const uint32_t secondary_outfit_id = 2'000'000'123u;

  auto rgba = makeRgba(32, 32, 0);
  setPixelAlpha(rgba, 32, 7, 9, 255);

  cache.storeFromRgba(sparse_boundary, 32, 32, rgba);
  cache.storeFromRgba(secondary_outfit_id, 32, 32, rgba);

  require(cache.hasMask(sparse_boundary), "sparse boundary ID missing");
  require(cache.hasMask(secondary_outfit_id), "secondary outfit ID missing");
  require(cache.size() == 2, "expected 2 sparse entries");
  require(cache.isPixelOpaque(sparse_boundary, 7, 9),
          "sparse boundary pixel check failed");
  require(cache.isPixelOpaque(secondary_outfit_id, 7, 9),
          "secondary outfit pixel check failed");
  require(!cache.isPixelOpaque(secondary_outfit_id, 8, 9),
          "secondary outfit transparent pixel check failed");

  // Overwrite sparse entry with empty buffer
  auto empty = makeRgba(32, 32, 0);
  cache.storeFromRgba(secondary_outfit_id, 32, 32, empty);
  require(cache.size() == 2, "overwrite must not double-count size()");
  require(!cache.isPixelOpaque(secondary_outfit_id, 7, 9),
          "overwritten sparse entry should now be empty");
}

void testChebyshevRadiusAndClear() {
  SpriteAlphaMaskCache cache;

  auto rgba = makeRgba(32, 32, 0);
  setPixelAlpha(rgba, 32, 16, 16, 255);
  setPixelAlpha(rgba, 32, 0, 0, 255);
  cache.storeFromRgba(50, 32, 32, rgba);

  // Chebyshev r = 4 around (16, 16): max(|dx|, |dy|) <= 4 hits
  require(cache.isPixelOpaqueInRadius(50, 16, 16, 4), "center must hit");
  require(cache.isPixelOpaqueInRadius(50, 12, 12, 4), "(-4,-4) must hit");
  require(cache.isPixelOpaqueInRadius(50, 20, 20, 4), "(+4,+4) must hit");
  require(cache.isPixelOpaqueInRadius(50, 16, 20, 4), "(0,+4) must hit");
  require(cache.isPixelOpaqueInRadius(50, 20, 16, 4), "(+4,0) must hit");

  // Distance 5 must miss
  require(!cache.isPixelOpaqueInRadius(50, 11, 16, 4), "(-5,0) must miss");
  require(!cache.isPixelOpaqueInRadius(50, 16, 21, 4), "(0,+5) must miss");
  require(!cache.isPixelOpaqueInRadius(50, 21, 21, 4), "(+5,+5) must miss");

  // Edge clamping near (0, 0): query at (-3, -3) with r=4 reaches (0, 0)
  require(cache.isPixelOpaqueInRadius(50, -3, -3, 4),
          "near-edge query within radius must hit (0,0)");
  require(!cache.isPixelOpaqueInRadius(50, -5, 0, 4),
          "out-of-range negative query must miss");

  // Radius <= 0 falls back to exact pixel
  require(cache.isPixelOpaqueInRadius(50, 16, 16, 0), "r=0 exact hit");
  require(!cache.isPixelOpaqueInRadius(50, 17, 16, 0), "r=0 adjacent miss");
  constexpr int kMax = std::numeric_limits<int>::max();
  constexpr int kMin = std::numeric_limits<int>::min();
  require(!cache.isPixelOpaqueInRadius(50, kMax, 0, 4) &&
              !cache.isPixelOpaqueInRadius(50, kMin, 0, 4) &&
              cache.isPixelOpaqueInRadius(50, 0, 0, kMax) &&
              cache.isPixelOpaqueInRadius(50, kMax, kMax, kMax) &&
              !cache.isPixelOpaqueInRadius(50, kMax, kMax, kMax - 32),
          "INT_MIN/INT_MAX radius clamp check failed");

  // Also add a sparse entry then clear()
  cache.storeFromRgba(2'000'000'001u, 32, 32, rgba);
  cache.clear();
  require(cache.size() == 0, "clear() must reset size to 0");
  require(!cache.hasMask(50) && !cache.hasMask(2'000'000'001u),
          "clear() must remove direct and sparse entries");
  require(cache.getDimensions(50) == std::pair<uint16_t, uint16_t>(0, 0),
          "clear() must reset dimensions");
}

void testTaggedPartsSilhouetteBuilder() {
  using MapEditor::Rendering::SilhouetteMaskRole;
  using MapEditor::Rendering::UnifiedMaskData;
  using MapEditor::Rendering::UnifiedSilhouetteResult;
  using MapEditor::Rendering::SilhouetteRaster::TaggedPartsMaskInput;
  using MapEditor::Rendering::SilhouetteRaster::TaggedSpritePart;
  using MapEditor::Rendering::SpritePartRect;

  auto countMask = [](const UnifiedMaskData &m, size_t &vis, size_t &occ) {
    vis = 0;
    occ = 0;
    for (const uint8_t b : m.packed_r8) {
      if ((b & UnifiedMaskData::kBitVisible) != 0u) ++vis;
      if ((b & UnifiedMaskData::kBitOccluded) != 0u) ++occ;
    }
  };
  auto sampleAt = [](const UnifiedMaskData &m, int wx, int wy) -> uint8_t {
    return m.at(wx - m.min_x, wy - m.min_y);
  };

  SpriteAlphaMaskCache cache;

  // 1) Single 32x32 sprite with a 10x10 opaque square centered at [11..20].
  auto square = makeRgba(32, 32, 0);
  for (int y = 11; y <= 20; ++y) {
    for (int x = 11; x <= 20; ++x) {
      setPixelAlpha(square, 32, x, y, 255);
    }
  }
  cache.storeFromRgba(100, 32, 32, square);

  const TaggedSpritePart single_part{
      SpritePartRect{100, 0.0f, 0.0f, 32.0f, 32.0f, 32, 32},
      SilhouetteMaskRole::Target, false};
  TaggedPartsMaskInput in{};
  in.parts = std::span(&single_part, 1);
  in.alpha_cache = &cache;
  UnifiedSilhouetteResult res;
  require(MapEditor::Rendering::SilhouetteRaster::buildFromTaggedParts(in, res) &&
              res.mask.isValid(),
          "10x10 square must build valid UnifiedMaskData");
  size_t vis = 0;
  size_t occ = 0;
  countMask(res.mask, vis, occ);
  require(res.mask.min_local_px == glm::vec2(11.0f, 11.0f) &&
              res.mask.max_local_px == glm::vec2(21.0f, 21.0f),
          "tight mask bounds must match opaque 10x10 square");
  require(vis == 100u && occ == 0u,
          "10x10 square must rasterize 100 visible / 0 occluded texels");
  require((sampleAt(res.mask, 11, 11) &
           (UnifiedMaskData::kBitEdgeTop | UnifiedMaskData::kBitEdgeLeft)) ==
              (UnifiedMaskData::kBitEdgeTop | UnifiedMaskData::kBitEdgeLeft) &&
          (sampleAt(res.mask, 20, 20) &
           (UnifiedMaskData::kBitEdgeBot | UnifiedMaskData::kBitEdgeRight)) ==
              (UnifiedMaskData::kBitEdgeBot | UnifiedMaskData::kBitEdgeRight) &&
          (sampleAt(res.mask, 15, 15) & UnifiedMaskData::kEdgeMask) == 0u,
          "10x10 square edge bits must be set on perimeter and clear in interior");

  // 2) Two adjacent 32x32 opaque parts touching at x = 0 (seam must disappear).
  auto solid = makeRgba(32, 32, 255);
  cache.storeFromRgba(101, 32, 32, solid);
  cache.storeFromRgba(102, 32, 32, solid);
  const TaggedSpritePart pair_parts[2] = {
      {{101, -32.0f, 0.0f, 32.0f, 32.0f, 32, 32}, SilhouetteMaskRole::Target, false},
      {{102, 0.0f, 0.0f, 32.0f, 32.0f, 32, 32}, SilhouetteMaskRole::Target, false},
  };
  in.parts = pair_parts;
  require(MapEditor::Rendering::SilhouetteRaster::buildFromTaggedParts(in, res) &&
              res.mask.isValid(),
          "adjacent multi-tile sprites must build valid merged mask");
  countMask(res.mask, vis, occ);
  require(res.mask.min_local_px == glm::vec2(-32.0f, 0.0f) &&
              res.mask.max_local_px == glm::vec2(32.0f, 32.0f) &&
              vis == 2048u && occ == 0u,
          "merged 64x32 bounds/pixel count mismatch");
  require((sampleAt(res.mask, -1, 16) & UnifiedMaskData::kBitEdgeRight) == 0u &&
              (sampleAt(res.mask, 0, 16) & UnifiedMaskData::kBitEdgeLeft) == 0u,
          "adjacent solid multi-tile sprites must eliminate internal seam at x=0");

  // 3) Missing mask reports had_missing_masks == true and invalid mask.
  const TaggedSpritePart missing_part{
      {999, 4.0f, 6.0f, 32.0f, 32.0f, 32, 32}, SilhouetteMaskRole::Target, false};
  in.parts = std::span(&missing_part, 1);
  require(!MapEditor::Rendering::SilhouetteRaster::buildFromTaggedParts(in, res) &&
              res.had_missing_masks && !res.mask.isValid(),
          "missing mask must fail build and flag had_missing_masks");

  // 4) Occluder clipping: hit [8..23]x[8..23] covered on right half x>=16.
  auto hit_sq = makeRgba(32, 32, 0);
  for (int y = 8; y <= 23; ++y) {
    for (int x = 8; x <= 23; ++x) {
      setPixelAlpha(hit_sq, 32, x, y, 255);
    }
  }
  auto occ_rect = makeRgba(32, 32, 0);
  for (int y = 0; y < 32; ++y) {
    for (int x = 16; x < 32; ++x) {
      setPixelAlpha(occ_rect, 32, x, y, 255);
    }
  }
  cache.storeFromRgba(200, 32, 32, hit_sq);
  cache.storeFromRgba(201, 32, 32, occ_rect);

  const TaggedSpritePart occ_pair[2] = {
      {{200, 0.0f, 0.0f, 32.0f, 32.0f, 32, 32}, SilhouetteMaskRole::Target, false},
      {{201, 0.0f, 0.0f, 32.0f, 32.0f, 32, 32}, SilhouetteMaskRole::Occluder, false},
  };
  in.parts = occ_pair;
  require(MapEditor::Rendering::SilhouetteRaster::buildFromTaggedParts(in, res) &&
              res.mask.isValid(),
          "partially occluded target must build valid GPU mask");
  countMask(res.mask, vis, occ);
  require(res.mask.min_local_px == glm::vec2(8.0f, 8.0f) &&
              res.mask.max_local_px == glm::vec2(16.0f, 24.0f),
          "visible bounds must clip to unoccluded left half");
  require(vis == 128u && occ == 128u,
          "half-occluded 16x16 square must have 128 visible / 128 occluded texels");
  require((sampleAt(res.mask, 16, 16) & UnifiedMaskData::kBitOccluded) != 0u &&
              (sampleAt(res.mask, 16, 16) & UnifiedMaskData::kBitVisible) == 0u,
          "occluded right half must encode kBitOccluded");
  require((sampleAt(res.mask, 15, 16) & UnifiedMaskData::kBitEdgeRight) == 0u &&
              (sampleAt(res.mask, 8, 16) & UnifiedMaskData::kBitEdgeLeft) != 0u &&
              (sampleAt(res.mask, 12, 8) & UnifiedMaskData::kBitEdgeTop) != 0u &&
              (sampleAt(res.mask, 12, 23) & UnifiedMaskData::kBitEdgeBot) != 0u,
          "occluded right boundary must suppress fake seam while outer 3 edges remain set");
}

void testHoverContourOcclusion() {
  using MapEditor::Rendering::HoverContourOcclusion;
  using MapEditor::Rendering::HoverTargetInfo;
  using MapEditor::Rendering::SelectionPickContext;
  using MapEditor::Domain::ChunkedMap;
  using MapEditor::Domain::Item;
  using MapEditor::Domain::ItemDefinition;
  using MapEditor::Domain::Position;
  using MapEditor::Domain::Selection::SelectionEntry;
  using MapEditor::Services::ClientDataService;

  SpriteAlphaMaskCache cache;
  auto hit_sq = makeRgba(32, 32, 0);
  for (int y = 8; y <= 23; ++y) {
    for (int x = 8; x <= 23; ++x) {
      setPixelAlpha(hit_sq, 32, x, y, 255);
    }
  }
  auto occ_top = makeRgba(32, 32, 0);
  for (int y = 0; y < 32; ++y) {
    for (int x = 16; x < 32; ++x) {
      setPixelAlpha(occ_top, 32, x, y, 255);
    }
  }
  auto occ_se = makeRgba(32, 32, 0);
  for (int y = 0; y < 16; ++y) {
    for (int x = 0; x < 16; ++x) {
      setPixelAlpha(occ_se, 32, x, y, 255);
    }
  }
  cache.storeFromRgba(300, 32, 32, hit_sq);
  cache.storeFromRgba(301, 32, 32, occ_top);
  cache.storeFromRgba(302, 32, 32, occ_se);

  ClientDataService client_data;
  std::vector<ItemDefinition> defs;
  auto addDef = [&](uint16_t id, uint32_t sid) {
    ItemDefinition d;
    d.server_id = id;
    d.sprite_ids = {sid};
    defs.push_back(std::move(d));
  };
  addDef(1000, 300);
  addDef(1001, 301);
  addDef(1002, 302);
  client_data.getMutableItemDefinitionStore().setItems(std::move(defs));

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  const Position p{10, 10, 7};
  auto *tile = map.getOrCreateTile(p);
  tile->addItem(std::make_unique<Item>(1000));
  tile->addItem(std::make_unique<Item>(1001)); // covers right half x>=16

  // Front neighbor SE tile (11,11,7): draw_offset (24,12) places sprite at (8,20)..(23,35)
  // covering only the bottom strip (y>=20) of hit [8..23]x[8..23].
  auto *se = map.getOrCreateTile(Position(11, 11, 7));
  client_data.getItemTypes()[2].draw_offset_x = 24;
  client_data.getItemTypes()[2].draw_offset_y = 12;
  se->addItem(std::make_unique<Item>(1002));

  HoverTargetInfo hit{SelectionEntry::forItem(p, 0, 1000), {0, 0}, {32, 32}};
  SelectionPickContext ctx{};
  ctx.build_hover_contour = true;
  ctx.allow_lazy_decode = false;
  HoverContourOcclusion::buildOccludedContour(map, hit, &client_data, nullptr,
                                              &cache, ctx, 7, 7, 4);
  using MapEditor::Rendering::UnifiedMaskData;
  require(hit.mask.isValid(), "occluded hover must build valid GPU UnifiedMaskData");
  require(hit.rect_min_local_px == glm::vec2(8.0f, 8.0f) &&
              hit.rect_max_local_px == glm::vec2(16.0f, 20.0f) &&
              hit.mask.min_local_px == glm::vec2(8.0f, 8.0f) &&
              hit.mask.max_local_px == glm::vec2(16.0f, 20.0f),
          "visible bounds must reflect same-tile + SE neighbor occlusion");
  size_t vis = 0;
  size_t occ = 0;
  for (const uint8_t b : hit.mask.packed_r8) {
    if ((b & UnifiedMaskData::kBitVisible) != 0u) ++vis;
    if ((b & UnifiedMaskData::kBitOccluded) != 0u) ++occ;
  }
  require(vis == 96u && occ == 160u,
          "same-tile + SE occlusion must leave 8x12=96 visible / 160 occluded texels");
  auto sampleHit = [&](int wx, int wy) -> uint8_t {
    return hit.mask.at(wx - hit.mask.min_x, wy - hit.mask.min_y);
  };
  require((sampleHit(12, 8) & UnifiedMaskData::kBitEdgeTop) != 0u &&
              (sampleHit(8, 14) & UnifiedMaskData::kBitEdgeLeft) != 0u &&
              (sampleHit(15, 14) & UnifiedMaskData::kBitEdgeRight) == 0u &&
              (sampleHit(12, 19) & UnifiedMaskData::kBitEdgeBot) == 0u,
          "only top-left and left visible silhouette edges should remain set");

  // SmartSelectionStrategy::pickHoverTarget builds solid rect GPU mask when no sprite_manager.
  MapEditor::Rendering::SmartSelectionStrategy smart(&client_data);
  MapEditor::Domain::SelectionSettings sel_settings;
  SelectionPickContext smart_ctx{};
  smart_ctx.selection_settings = &sel_settings;
  auto smart_hit = smart.pickHoverTarget(&map, p, {1.0f, 1.0f}, smart_ctx);
  require(smart_hit.isValid() &&
              smart_hit.entry == SelectionEntry::forItem(p, 1, 1001),
          "SmartSelectionStrategy::pickHoverTarget must pick top item");
  size_t smart_vis = 0;
  size_t smart_occ = 0;
  for (const uint8_t b : smart_hit.mask.packed_r8) {
    if ((b & UnifiedMaskData::kBitVisible) != 0u) ++smart_vis;
    if ((b & UnifiedMaskData::kBitOccluded) != 0u) ++smart_occ;
  }
  require(smart_hit.mask.isValid() && smart_vis == 1024u && smart_occ == 0u &&
              smart_hit.mask.min_local_px == glm::vec2(0.0f, 0.0f) &&
              smart_hit.mask.max_local_px == glm::vec2(32.0f, 32.0f),
          "Smart hover without sprite_manager must build full 32x32 rect GPU mask");
}

void testSpriteVisualSignatureEdgeCases() {
  using MapEditor::Rendering::SpriteVisualSignature;
  using MapEditor::Rendering::SpriteVisualSignatureCache;
  auto empty = makeRgba(32, 32, 2);
  require(!SpriteVisualSignature::computeFromRgba(0, 32, empty).valid &&
              !SpriteVisualSignature::computeFromRgba(32, 32, empty).valid,
          "zero-dim and alpha<=2 sprites must be invalid");
  std::vector<uint8_t> trunc(16, 255);
  require(!SpriteVisualSignature::computeFromRgba(32, 32, trunc).valid,
          "truncated RGBA must be invalid");
  auto glass = makeRgba(16, 8, 10);
  const auto gsig = SpriteVisualSignature::computeFromRgba(16, 8, glass);
  require(gsig.valid && SpriteVisualSignature::computeSimilarity(gsig, gsig) > 0.999f,
          "translucent non-32x32 sprite must produce valid signature");
  SpriteVisualSignature zero_sig, nan_sig;
  require(!zero_sig.finalizeAccumulated() && !zero_sig.valid, "0-weight must fail");
  nan_sig.color_hist[0] = std::numeric_limits<float>::quiet_NaN();
  require(!nan_sig.finalizeAccumulated() && !nan_sig.valid, "NaN must fail");
  SpriteVisualSignature twice = gsig;
  require(twice.finalizeAccumulated() && twice.finalizeAccumulated() && twice.valid &&
              SpriteVisualSignature::computeSimilarity(gsig, twice) > 0.999f,
          "double finalizeAccumulated must remain normalized and valid");
  SpriteVisualSignatureCache sig_cache;
  for (uint32_t id = 1; id <= SpriteVisualSignatureCache::kMaxEntries; ++id)
    sig_cache.store(id, gsig);
  require(sig_cache.size() == SpriteVisualSignatureCache::kMaxEntries, "full cap");
  sig_cache.store(1, twice);
  require(sig_cache.size() == SpriteVisualSignatureCache::kMaxEntries, "no evict");
  const uint32_t overflow_id =
      static_cast<uint32_t>(SpriteVisualSignatureCache::kMaxEntries) + 1u;
  sig_cache.store(overflow_id, gsig);
  require(sig_cache.size() == 1 && sig_cache.find(overflow_id) != nullptr &&
              sig_cache.find(1) == nullptr,
          "overflow must clear before inserting new key");
  sig_cache.clear();
  require(sig_cache.size() == 0, "clear must reset visual signature cache");

  // Sparse Top-24 OKLab quantization & similarity
  std::vector<uint8_t> red_px(32u * 32u * 4u, 0u);
  std::vector<uint8_t> blue_px(32u * 32u * 4u, 0u);
  for (size_t i = 0; i < red_px.size(); i += 4u) {
    red_px[i + 0] = 220u; red_px[i + 1] = 35u; red_px[i + 2] = 30u; red_px[i + 3] = 255u;
    blue_px[i + 0] = 30u; blue_px[i + 1] = 65u; blue_px[i + 2] = 225u; blue_px[i + 3] = 255u;
  }
  const auto red_sig = SpriteVisualSignature::computeFromRgba(32, 32, red_px);
  const auto blue_sig = SpriteVisualSignature::computeFromRgba(32, 32, blue_px);
  const auto red_sparse = red_sig.toSparseTop24();
  const auto blue_sparse = blue_sig.toSparseTop24();
  require(red_sparse.valid() && blue_sparse.valid(), "sparse OKLab histograms must be valid");
  uint32_t weight_sum = 0;
  for (size_t i = 0; i < red_sparse.count; ++i) {
    weight_sum += red_sparse.bins[i].second;
    if (i > 0) {
      require(red_sparse.bins[i - 1].first < red_sparse.bins[i].first,
              "sparse OKLab bins must be sorted strictly ascending by bin index");
    }
  }
  require(weight_sum == MapEditor::Services::Visual::SparseOklabHistogram::kWeightScale,
          "sparse OKLab weights must sum to 65535");
  require(SpriteVisualSignature::computeSparseSimilarity(red_sparse, red_sparse) > 0.999f,
          "sparse OKLab self-similarity must be ~1.0");
  require(SpriteVisualSignature::computeSparseSimilarity(red_sparse, blue_sparse) < 0.05f,
          "sparse OKLab red vs blue similarity must be near 0");
}

} // namespace

TME_TEST_MAIN(SpriteAlphaMaskCacheTests) {
  try {
    testDefaultAlphaThresholdAndFringeFiltering();
    testTranslucentFallbackThreshold();
    testEmptySpriteZeroSlabWords();
    testNonStandardDimensions();
    testSparseHighIds();
    testChebyshevRadiusAndClear();
    testTaggedPartsSilhouetteBuilder();
    testHoverContourOcclusion();
    testSpriteVisualSignatureEdgeCases();
    std::cout << "SpriteAlphaMaskCacheTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "SpriteAlphaMaskCacheTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
