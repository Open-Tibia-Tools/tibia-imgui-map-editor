#pragma once

#include "Core/FloorVisibilityMode.h"
#include "Domain/Position.h"
#include "Presentation/Overlays/PreviewOverlayTypes.h"
#include "Services/Preview/PreviewOcclusionCollector.h"
#include "Services/Preview/PreviewTypes.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
}

namespace MapEditor::Services {
class ClientDataService;
class TechnicalItemRegistry;
} // namespace MapEditor::Services

namespace MapEditor::Presentation {

struct PreviewFrameCacheKey {
  uint64_t previewRevision = 0;
  const Services::Preview::PreviewTileData *tilesPtr = nullptr;
  size_t tilesSize = 0;
  Domain::Position anchor{0, 0, 0};
  const Domain::ChunkedMap *map = nullptr;
  uint32_t mapRevision = 0;
  const Services::ClientDataService *clientData = nullptr;
  const Services::TechnicalItemRegistry *techItems = nullptr;
  int viewFloor = -1;
  bool showAllFloors = true;
  Core::FloorVisibilityMode floorVisibilityMode =
      Core::FloorVisibilityMode::ClientVisible;

  bool operator==(const PreviewFrameCacheKey &) const = default;
};

struct PreviewTileLookupTable {
  struct Slot {
    uint64_t key = 0;
    uint32_t gen = 0;
    uint32_t zone_color = 0;
    bool is_invalid = false;
  };

  std::vector<Slot> slots;
  uint32_t gen = 0;

  [[nodiscard]] static uint64_t packKey(int32_t x, int32_t y,
                                        int32_t z) noexcept {
    const uint64_t ux =
        static_cast<uint64_t>(static_cast<uint32_t>(x) & 0xFFFFFFu);
    const uint64_t uy =
        static_cast<uint64_t>(static_cast<uint32_t>(y) & 0xFFFFFFu);
    const uint64_t uz =
        static_cast<uint64_t>(static_cast<uint32_t>(z) & 0xFFFFu);
    return (uz << 48) | (uy << 24) | ux;
  }

  [[nodiscard]] static size_t hashKey(uint64_t k) noexcept {
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdULL;
    k ^= k >> 33;
    k *= 0xc4ceb9fe1a85ec53ULL;
    k ^= k >> 33;
    return static_cast<size_t>(k);
  }

  void rebuild(const std::vector<Services::Preview::PreviewTileData> &tiles) {
    size_t desired = 64;
    const size_t minSlots = tiles.size() * 2 + 1;
    while (desired < minSlots) {
      desired <<= 1;
    }
    if (slots.size() < desired) {
      slots.assign(desired, Slot{});
      gen = 1;
    } else {
      ++gen;
      if (gen == 0) {
        for (auto &slot : slots) {
          slot.gen = 0;
        }
        gen = 1;
      }
    }

    const size_t mask = slots.size() - 1;
    for (const auto &t : tiles) {
      const uint64_t key = packKey(t.relativePosition.x, t.relativePosition.y,
                                   t.relativePosition.z);
      size_t idx = hashKey(key) & mask;
      while (slots[idx].gen == gen && slots[idx].key != key) {
        idx = (idx + 1) & mask;
      }
      auto &slot = slots[idx];
      if (slot.gen != gen) {
        slot.key = key;
        slot.gen = gen;
        slot.zone_color = t.zone_color;
        slot.is_invalid = t.is_invalid;
      } else if (t.zone_color != 0) {
        slot.zone_color = t.zone_color;
        slot.is_invalid = t.is_invalid;
      }
    }
  }

  [[nodiscard]] const Slot *find(int32_t x, int32_t y,
                                 int32_t z) const noexcept {
    if (slots.empty()) {
      return nullptr;
    }
    const uint64_t key = packKey(x, y, z);
    const size_t mask = slots.size() - 1;
    size_t idx = hashKey(key) & mask;
    while (slots[idx].gen == gen) {
      if (slots[idx].key == key) {
        return &slots[idx];
      }
      idx = (idx + 1) & mask;
    }
    return nullptr;
  }
};

struct PreviewFrameCache {
  PreviewFrameCacheKey key{};
  bool valid = false;
  bool pass2SpansBuilt = false;
  bool pass2OutlineBuilt = false;
  bool hasAnyZone = false;
  size_t eraseTileCount = 0;

  PreviewTileLookupTable tileLookup;
  std::vector<PreviewRenderEntry> renderEntries;
  std::vector<PreviewEraseSpan> eraseSpans;
  std::vector<PreviewEraseSpan> eraseSpanScratch;
  std::vector<PreviewZoneSpan> zoneSpans;
  std::vector<PreviewZoneSpan> spanSortScratch;
  std::vector<PreviewEdgeSegment> zoneEdges;
  std::vector<PreviewEdgeSegment> outlineEdges;
  std::vector<size_t> specialOverlayIndices;
  Services::Preview::PreviewOcclusionScratch occlusionScratch;

  void reset() {
    valid = false;
    pass2SpansBuilt = false;
    pass2OutlineBuilt = false;
    hasAnyZone = false;
    eraseTileCount = 0;
    occlusionScratch.occluders.clear();
    eraseSpans.clear();
    zoneSpans.clear();
    zoneEdges.clear();
    outlineEdges.clear();
    specialOverlayIndices.clear();
  }
};

} // namespace MapEditor::Presentation
