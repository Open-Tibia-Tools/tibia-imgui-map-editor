#pragma once

#include "Services/Tooltips/MapCardTypes.h"

namespace MapEditor::Services::Tooltips {

class TileAttributeCardProvider final : public IMapCardProvider {
public:
  static constexpr std::string_view kProviderId = "tile_attribute";
  static constexpr int16_t kSortPriority = 50;
  static constexpr size_t kMaxVisibleContainerSlots = 32u;
  static constexpr int kContainerGridCols = 5;
  static constexpr uint8_t kMaxReadableTextLines = 12u;

  [[nodiscard]] std::string_view id() const noexcept override {
    return kProviderId;
  }
  [[nodiscard]] std::span<const Core::Tooltips::MapCardSlotDescriptor>
  slotDescriptors() const noexcept override {
    return std::span(Core::Tooltips::BuiltinMapCardSlots::kBuiltinMapCardSlots)
        .first<6>();
  }
  [[nodiscard]] Core::Tooltips::MapCardZoomTier
  minZoomTier() const noexcept override {
    return Core::Tooltips::MapCardZoomTier::Item;
  }
  [[nodiscard]] uint32_t invalidationMask() const noexcept override {
    return MapCardInvalidation::ChunkTiles | MapCardInvalidation::Towns |
           MapCardInvalidation::ClientCatalog;
  }
  [[nodiscard]] bool
  isEnabled(const Domain::ChunkedMap &map, const ViewSettings &settings,
            const MapCardRuntimeFlags &flags) const noexcept override;

  [[nodiscard]] bool isChunkLocal() const noexcept override { return true; }
  [[nodiscard]] bool
  variesBetweenItemAndContainerTier() const noexcept override {
    return true;
  }

  void collect(const MapCardCollectContext &ctx) const override;
  void collectChunk(const Domain::Chunk &chunk,
                    const MapCardCollectContext &ctx) const override;
};

} // namespace MapEditor::Services::Tooltips
