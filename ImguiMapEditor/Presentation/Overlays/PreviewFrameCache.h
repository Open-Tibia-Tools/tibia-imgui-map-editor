#pragma once

#include "Core/FloorVisibilityMode.h"
#include "Domain/Position.h"
#include "Presentation/Overlays/PreviewOverlayTypes.h"
#include "Services/Preview/PreviewOcclusionCollector.h"
#include <cstddef>
#include <cstdint>
#include <optional>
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
  uint64_t providerId = 0;
  size_t tilesSize = 0;
  Domain::Position anchor{0, 0, 0};
  const Domain::ChunkedMap *map = nullptr;
  uint32_t mapRevision = 0;
  const Services::ClientDataService *clientData = nullptr;
  const Services::TechnicalItemRegistry *techItems = nullptr;
  std::optional<int> viewFloor;
  bool showAllFloors = true;
  Core::FloorVisibilityMode floorVisibilityMode =
      Core::FloorVisibilityMode::ClientVisible;

  bool operator==(const PreviewFrameCacheKey &) const = default;
};

struct PreviewFrameCache {
  PreviewFrameCacheKey key{};
  bool valid = false;
  bool hasAnyZone = false;
  bool hasAnyEraseFootprint = false;
  bool hasAnyErasePreview = false;
  size_t eraseTileCount = 0;

  std::vector<PreviewRenderEntry> renderEntries;
  std::vector<PreviewEraseSpan> eraseSpans;
  std::vector<PreviewEraseSpan> eraseSpanScratch;
  std::vector<size_t> specialOverlayIndices;
  Services::Preview::PreviewOcclusionScratch occlusionScratch;

  void reset() {
    valid = false;
    hasAnyZone = false;
    hasAnyEraseFootprint = false;
    hasAnyErasePreview = false;
    eraseTileCount = 0;
    occlusionScratch.occluders.clear();
    eraseSpans.clear();
    specialOverlayIndices.clear();
  }
};

} // namespace MapEditor::Presentation
