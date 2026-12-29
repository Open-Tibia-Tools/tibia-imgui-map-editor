#include "Core/RenderLodPolicy.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

using MapEditor::Core::PreviewDetailTier;
using MapEditor::Core::RenderLodPolicy;
using MapEditor::Domain::ChunkBitmask32;
using MapEditor::Domain::ChunkCoord;
using MapEditor::Domain::ChunkTileMask;
using MapEditor::Domain::DirtyChunkDelta;
using MapEditor::Domain::Position;
using MapEditor::Domain::ViewportTileBounds;
using MapEditor::Domain::packChunkKey;
using MapEditor::Domain::unpackChunkKey;

void require(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

std::unordered_set<uint64_t> collectSet(const ChunkTileMask &mask) {
  std::unordered_set<uint64_t> out;
  mask.forEachPosition([&](const Position &p) {
    require(out.insert(p.pack()).second, "forEachPosition yielded duplicate");
  });
  require(out.size() == mask.tileCount(), "forEachPosition count != tileCount");
  return out;
}

void testPackUnpackAndPointOps() {
  for (const ChunkCoord c : {ChunkCoord{0, 0, 7}, ChunkCoord{-1, -2, 0},
                             ChunkCoord{-1024, 2048, 15},
                             ChunkCoord{5, -7, -3}}) {
    const ChunkCoord unpacked = unpackChunkKey(c.pack());
    require(unpacked == c, "ChunkCoord pack/unpack mismatch");
  }

  ChunkTileMask mask;
  require(mask.empty() && mask.tileCount() == 0u && mask.chunkCount() == 0u,
          "new mask must be empty");

  const uint64_t gen0 = mask.getGeneration();
  require(mask.set({31, 31, 7}), "first set must return true");
  require(!mask.set({31, 31, 7}), "duplicate set must return false");
  require(mask.getGeneration() == gen0 + 1u,
          "duplicate set must not bump generation");

  require(mask.set({-1, -33, 5}), "negative coord set must succeed");
  require(mask.contains({31, 31, 7}) && mask.contains({-1, -33, 5}),
          "contains mismatch");
  require(!mask.contains({32, 31, 7}), "unset neighbor must not be contained");
  require(mask.tileCount() == 2u && mask.chunkCount() == 2u,
          "tile/chunk count mismatch");
  require(mask.getMinTile() == Position{-1, -33, 5}, "min bounds mismatch");
  require(mask.getMaxTile() == Position{31, 31, 7}, "max bounds mismatch");

  // Clearing boundary tile must shrink AABB accurately.
  require(mask.clear({-1, -33, 5}), "clear existing tile must return true");
  require(!mask.clear({-1, -33, 5}), "clearing twice must return false");
  require(mask.chunkCount() == 1u && mask.tileCount() == 1u,
          "empty chunk must be pruned");
  require(mask.getMinTile() == Position{31, 31, 7} &&
              mask.getMaxTile() == Position{31, 31, 7},
          "AABB must tighten after boundary clear");

  require(mask.clear({31, 31, 7}), "clear last tile must return true");
  require(mask.empty() && mask.chunkCount() == 0u, "mask must be empty");
}

void testStampRowSpanMultiChunkAndNegative() {
  ChunkTileMask mask;

  // Reversed range is a no-op.
  require(!mask.stampRowSpan(7, 10, 5, 7), "x0 > x1 must be a no-op");
  require(mask.empty(), "mask must remain empty on reversed span");

  // Span crossing negative chunks (-2, -1) into positive chunks (0, 1, 2).
  constexpr int32_t x0 = -35;
  constexpr int32_t x1 = 68;
  require(mask.stampRowSpan(-1, x0, x1, 7), "multi-chunk span must mutate");
  require(!mask.stampRowSpan(-1, x0, x1, 7),
          "re-stamping identical span must be a no-op");

  const size_t expected = static_cast<size_t>(x1 - x0 + 1);
  require(mask.tileCount() == expected, "row span tile count mismatch");
  require(mask.chunkCount() == 5u,
          "span [-35..68] must touch chunks -2, -1, 0, 1, 2");
  require(mask.getMinTile() == Position{x0, -1, 7} &&
              mask.getMaxTile() == Position{x1, -1, 7},
          "row span bounds mismatch");

  for (int32_t x = x0 - 2; x <= x1 + 2; ++x) {
    const bool inside = (x >= x0 && x <= x1);
    require(mask.contains(x, -1, 7) == inside, "row span membership mismatch");
  }

  // Exact single-chunk full row [0..31] checks no 1u<<32 UB.
  ChunkTileMask fullRow;
  require(fullRow.stampRowSpan(0, 0, 31, 7), "full 32-tile row failed");
  require(fullRow.tileCount() == 32u && fullRow.chunkCount() == 1u,
          "full 32-tile row count mismatch");
  const ChunkBitmask32 *ch = fullRow.findChunk(0, 0, 7);
  require(ch != nullptr && ch->rows[0] == 0xFFFFFFFFu && ch->count == 32u,
          "full 32-tile row bitmask mismatch");
}

void testStampBitmaskAtAndExtractFresh() {
  // Build an anchor-relative asymmetric mask spanning negative & positive coords.
  ChunkTileMask localMask;
  localMask.stampRowSpan(-2, -3, 2, 0);
  localMask.stampRowSpan(0, -1, 3, 0);
  localMask.set({1, 2, -1}); // relative multi-floor offset

  ChunkTileMask painted;
  painted.stampRowSpan(30, 29, 34, 7); // overlaps chunk seam (0,0)-(1,0)

  ChunkTileMask step;
  const Position origin{32, 32, 7};
  require(step.stampBitmaskAt(localMask, origin),
          "stampBitmaskAt must mutate empty target");

  // Verify every translated position is present.
  std::unordered_set<uint64_t> expectedStep;
  localMask.forEachPosition([&](const Position &rel) {
    expectedStep.insert(
        Position{rel.x + origin.x, rel.y + origin.y,
                 static_cast<int16_t>(rel.z + origin.z)}
            .pack());
  });
  require(collectSet(step) == expectedStep,
          "stampBitmaskAt translated positions mismatch");

  // Extract fresh tiles relative to `painted`.
  std::vector<Position> freshVec;
  step.extractFresh(painted, freshVec);
  ChunkTileMask freshMask;
  step.extractFreshMask(painted, freshMask);
  require(freshVec.size() == freshMask.tileCount(),
          "extractFresh vector and mask sizes must agree");

  std::unordered_set<uint64_t> expectedFresh;
  for (uint64_t pk : expectedStep) {
    if (!painted.contains(Position::unpack(pk))) {
      expectedFresh.insert(pk);
    }
  }
  std::unordered_set<uint64_t> gotFresh;
  for (const auto &p : freshVec) {
    require(gotFresh.insert(p.pack()).second, "extractFresh duplicate");
  }
  require(gotFresh == expectedFresh, "extractFresh position set mismatch");
  require(collectSet(freshMask) == expectedFresh, "extractFreshMask mismatch");

  // unionWith and subtractWith consistency.
  require(painted.unionWith(step), "unionWith must report change");
  require(!painted.unionWith(step), "second unionWith must be no-op");
  step.extractFresh(painted, freshVec);
  require(freshVec.empty(), "extractFresh after union must be empty");

  require(painted.subtractWith(freshMask), "subtractWith must remove fresh");
  for (uint64_t pk : expectedFresh) {
    require(!painted.contains(Position::unpack(pk)),
            "subtracted tile must be cleared");
  }
}

void testDilateAndErodeAcrossChunkSeams() {
  // 1. Single tiles at all 4 chunk corners + negative chunk seam (-1, -1).
  const std::array<Position, 5> seeds{{{0, 0, 7},
                                       {31, 0, 7},
                                       {0, 31, 7},
                                       {31, 31, 7},
                                       {-1, -1, 5}}};
  for (const Position &seed : seeds) {
    ChunkTileMask src;
    src.set(seed);
    ChunkTileMask dilated;
    src.dilate3x3(dilated);
    require(dilated.tileCount() == 9u,
            "single-tile dilate3x3 must yield 9 tiles");
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        require(dilated.contains(seed.x + dx, seed.y + dy, seed.z),
                "dilate3x3 missing 8-neighbor across seam");
      }
    }
    // Verify other floors untouched.
    require(!dilated.contains(seed.x, seed.y, static_cast<int16_t>(seed.z + 1)),
            "dilate3x3 must not leak across floors");

    // Eroding the 3x3 dilated block must recover ONLY the original seed!
    ChunkTileMask eroded;
    dilated.erode3x3(eroded);
    require(eroded.tileCount() == 1u && eroded.contains(seed),
            "erode3x3(dilate3x3(seed)) must recover exact seed across seams");
  }

  // 2. Large 50x50 square straddling 4 chunks around (32, 32) and negative (-1, -1).
  ChunkTileMask rect;
  for (int32_t y = -5; y <= 44; ++y) {
    rect.stampRowSpan(y, -5, 44, 7);
  }
  require(rect.tileCount() == 50u * 50u, "50x50 rect count mismatch");

  ChunkTileMask dilated;
  rect.dilate3x3(dilated);
  require(dilated.tileCount() == 52u * 52u, "50x50 dilated count mismatch");
  require(dilated.getMinTile() == Position{-6, -6, 7} &&
              dilated.getMaxTile() == Position{45, 45, 7},
          "50x50 dilated bounds mismatch");

  ChunkTileMask eroded;
  rect.erode3x3(eroded);
  require(eroded.tileCount() == 48u * 48u, "50x50 eroded count mismatch");
  require(eroded.getMinTile() == Position{-4, -4, 7} &&
              eroded.getMaxTile() == Position{43, 43, 7},
          "50x50 eroded bounds mismatch");

  // Self-aliasing safety: dilate3x3(self) and erode3x3(self).
  ChunkTileMask aliasMask;
  aliasMask.set({31, 31, 7});
  aliasMask.dilate3x3(aliasMask);
  require(aliasMask.tileCount() == 9u, "in-place dilate3x3 failed");
  aliasMask.erode3x3(aliasMask);
  require(aliasMask.tileCount() == 1u && aliasMask.contains({31, 31, 7}),
          "in-place erode3x3 failed");
}

void testPopcountInBoundsAndEarlyStop() {
  ChunkTileMask mask;
  // Fill 100x100 square across 16 chunks on floor 7: [-10..89] x [-10..89].
  for (int32_t y = -10; y <= 89; ++y) {
    mask.stampRowSpan(y, -10, 89, 7);
  }
  mask.stampRowSpan(10, 10, 19, 6); // 10 tiles on floor 6

  require(mask.popcountInBounds(-10, -10, 89, 89, 7) == 10000u,
          "full-box popcount mismatch");
  require(mask.popcountInBounds(0, 0, 63, 63, 7) == 64u * 64u,
          "2x2 exact chunk popcount mismatch");
  require(mask.popcountInBounds(-5, -5, 4, 4, 7) == 100u,
          "seam-straddling 10x10 popcount mismatch");
  require(mask.popcountInBounds(100, 100, 200, 200, 7) == 0u,
          "disjoint bounds popcount must be 0");

  // Early-stop threshold.
  const size_t capped = mask.popcountInBounds(-10, -10, 89, 89, 7, 1025u);
  require(capped >= 1025u && capped < 10000u,
          "popcountInBounds must early-stop once stop_after is reached");

  // Multi-floor ViewportTileBounds overload.
  const ViewportTileBounds vp{10, 10, 19, 19};
  require(mask.popcountInBounds(vp, 6, 7) == 110u,
          "multi-floor ViewportTileBounds popcount mismatch");
}

void testDirtyRingIncrementalAndWrapAroundResync() {
  ChunkTileMask mask;
  uint64_t consumerMaskId = 0u;
  uint64_t consumerCursor = 0u;
  std::vector<DirtyChunkDelta> deltas;

  // First sync on uninitialized consumer must request full resync.
  require(!mask.collectDirtyChunksSince(consumerMaskId, consumerCursor, deltas),
          "initial sync must return false for full resync");
  require(consumerMaskId == mask.getMaskId(), "maskId must be updated");

  // No mutations -> incremental true with empty delta list.
  require(mask.collectDirtyChunksSince(consumerMaskId, consumerCursor, deltas),
          "idle sync must return true");
  require(deltas.empty(), "idle sync must emit 0 deltas");

  // Multiple writes to same chunk must deduplicate to a single delta with latest rev.
  mask.set({0, 0, 7});
  mask.set({1, 0, 7});
  mask.set({2, 0, 7});
  mask.set({32, 0, 7});
  require(mask.collectDirtyChunksSince(consumerMaskId, consumerCursor, deltas),
          "incremental sync must succeed");
  require(deltas.size() == 2u,
          "same-chunk updates must deduplicate to 2 unique chunk deltas");
  for (const auto &d : deltas) {
    require(!d.removed, "active chunks must have removed == false");
    const ChunkBitmask32 *ch = mask.findChunk(d.coord);
    require(ch != nullptr && ch->rev == d.rev, "delta rev must match live chunk");
  }

  // Add then remove chunk -> emits removed == true once.
  mask.clear({32, 0, 7});
  require(mask.collectDirtyChunksSince(consumerMaskId, consumerCursor, deltas),
          "removal sync must succeed");
  require(deltas.size() == 1u && deltas[0].removed &&
              deltas[0].coord == ChunkCoord{1, 0, 7},
          "chunk removal delta mismatch");

  // clear() bumps mask_id -> consumer gets full resync false.
  mask.clear();
  require(!mask.collectDirtyChunksSince(consumerMaskId, consumerCursor, deltas),
          "clear() must force full resync via mask_id bump");

  // Overflow dirty ring (> kDirtyRingCapacity events) -> forces full resync.
  for (size_t i = 0; i <= ChunkTileMask::kDirtyRingCapacity + 5u; ++i) {
    mask.set({static_cast<int32_t>(i * 32u), 0, 7});
  }
  require(!mask.collectDirtyChunksSince(consumerMaskId, consumerCursor, deltas),
          "ring wrap-around must return false for full resync");
  require(mask.collectDirtyChunksSince(consumerMaskId, consumerCursor, deltas) &&
              deltas.empty(),
          "post-resync idle poll must return true with 0 deltas");
}

void testRenderLodPolicyThresholds() {
  require(RenderLodPolicy::kSpriteLodMinTilePx == 6.4f,
          "kSpriteLodMinTilePx must be 6.4f");
  require(RenderLodPolicy::kWysiwygMinTilePx == 8.0f,
          "kWysiwygMinTilePx must be 8.0f");
  require(RenderLodPolicy::kMaxWysiwygTiles == 512u,
          "kMaxWysiwygTiles must be 512");
  require(RenderLodPolicy::kMaxWysiwygChunks == 16u,
          "kMaxWysiwygChunks must be 16");

  // 2% zoom (0.64 px/tile) -> FootprintMaskLod.
  require(RenderLodPolicy::isFootprintMaskLod(0.02f),
          "2% zoom must be FootprintMaskLod");
  require(!RenderLodPolicy::isSpriteSilhouetteAllowed(0.02f),
          "2% zoom must disallow sprite silhouettes");
  require(RenderLodPolicy::resolvePreviewTier(0.02f, 1u, 1u) ==
              PreviewDetailTier::FootprintMaskLod,
          "2% zoom must resolve to FootprintMaskLod");

  // Invalid / non-positive / NaN zoom -> safe FootprintMaskLod fallback.
  require(RenderLodPolicy::isFootprintMaskLod(0.0f) &&
              RenderLodPolicy::isFootprintMaskLod(-1.0f) &&
              RenderLodPolicy::isFootprintMaskLod(
                  std::numeric_limits<float>::quiet_NaN()),
          "non-positive/NaN zoom must safely fall back to FootprintMaskLod");

  // 20% zoom (6.4 px/tile) -> ViewportSpriteLod (above LOD, below WYSIWYG 8px).
  require(!RenderLodPolicy::isFootprintMaskLod(0.20f),
          "20% zoom must exit FootprintMaskLod");
  require(!RenderLodPolicy::isSpriteSilhouetteAllowed(0.20f),
          "20% zoom (6.4px) must stay below 8px silhouette threshold");
  require(RenderLodPolicy::resolvePreviewTier(0.20f, 16u, 1u) ==
              PreviewDetailTier::ViewportSpriteLod,
          "20% zoom must resolve to ViewportSpriteLod");

  // 25% zoom (8.0 px/tile) -> FullWysiwyg when within tile/chunk caps.
  require(RenderLodPolicy::isSpriteSilhouetteAllowed(0.25f),
          "25% zoom (8.0px) must allow sprite silhouettes");
  require(RenderLodPolicy::resolvePreviewTier(0.25f, 512u, 16u) ==
              PreviewDetailTier::FullWysiwyg,
          "25% zoom within caps must resolve to FullWysiwyg");
  require(RenderLodPolicy::resolvePreviewTier(0.25f, 513u, 16u) ==
              PreviewDetailTier::ViewportSpriteLod,
          "exceeding tile cap must drop to ViewportSpriteLod");
  require(RenderLodPolicy::resolvePreviewTier(0.25f, 100u, 17u) ==
              PreviewDetailTier::ViewportSpriteLod,
          "exceeding chunk cap must drop to ViewportSpriteLod");

  // 100% zoom with 100x100 brush (10k tiles) -> ViewportSpriteLod.
  require(RenderLodPolicy::resolvePreviewTier(1.0f, 10000u, 16u) ==
              PreviewDetailTier::ViewportSpriteLod,
          "100x100 brush at 100% zoom must resolve to ViewportSpriteLod");
}

} // namespace

int main() {
  try {
    testPackUnpackAndPointOps();
    testStampRowSpanMultiChunkAndNegative();
    testStampBitmaskAtAndExtractFresh();
    testDilateAndErodeAcrossChunkSeams();
    testPopcountInBoundsAndEarlyStop();
    testDirtyRingIncrementalAndWrapAroundResync();
    testRenderLodPolicyThresholds();
    std::cout << "ChunkTileMaskTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "ChunkTileMaskTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
