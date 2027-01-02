#pragma once

#include "Services/Tooltips/MapCardTypes.h"

namespace MapEditor::Services::Tooltips {

class ZoneCardProvider final : public IMapCardProvider {
public:
  static constexpr std::string_view kProviderId = "zone";
  static constexpr int16_t kSortPriority = 40;

  [[nodiscard]] std::string_view id() const noexcept override {
    return kProviderId;
  }
  [[nodiscard]] std::span<const Core::Tooltips::MapCardSlotDescriptor>
  slotDescriptors() const noexcept override {
    return std::span(&Core::Tooltips::BuiltinMapCardSlots::kBuiltinMapCardSlots[7],
                     1u);
  }
  [[nodiscard]] Core::Tooltips::MapCardZoomTier
  minZoomTier() const noexcept override {
    return Core::Tooltips::MapCardZoomTier::Macro;
  }
  [[nodiscard]] uint32_t invalidationMask() const noexcept override {
    return static_cast<uint32_t>(MapCardInvalidation::Zones);
  }
  [[nodiscard]] bool
  isEnabled(const Domain::ChunkedMap &map, const ViewSettings &settings,
            const MapCardRuntimeFlags &flags) const noexcept override;

  void collect(const MapCardCollectContext &ctx) const override;
};

} // namespace MapEditor::Services::Tooltips
