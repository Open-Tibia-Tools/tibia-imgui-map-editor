#pragma once

#include "Services/Tooltips/MapCardTypes.h"
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace MapEditor::Services::Tooltips {

/**
 * Owns pluggable IMapCardProvider instances and evaluates enabled providers
 * against the active map format, ViewSettings, runtime flags, and zoom tier.
 */
class MapCardRegistry {
public:
  MapCardRegistry() = default;

  // Registers a provider (replaces any existing provider with the same id()).
  void registerProvider(std::unique_ptr<IMapCardProvider> provider);

  [[nodiscard]] const IMapCardProvider *
  findProvider(std::string_view id) const noexcept;

  [[nodiscard]] const std::vector<std::unique_ptr<IMapCardProvider>> &
  getProviders() const noexcept {
    return providers_;
  }

  [[nodiscard]] std::span<const Core::Tooltips::MapCardSlotDescriptor>
  getRegisteredSlots() const noexcept {
    return registered_slots_;
  }

  [[nodiscard]] uint8_t getMaxRegisteredSlot() const noexcept {
    return max_registered_slot_;
  }

  // Returns a bitmask (bit i => providers_[i] active) for the current frame.
  // Supports up to 64 registered providers.
  [[nodiscard]] uint64_t
  computeEnabledMask(const Domain::ChunkedMap &map,
                     const ViewSettings &settings,
                     const MapCardRuntimeFlags &flags,
                     Core::Tooltips::MapCardZoomTier zoom_tier) const noexcept;

  [[nodiscard]] uint64_t getRegistryEpoch() const noexcept {
    return registry_epoch_;
  }

  [[nodiscard]] static MapCardRegistry createDefaults();

private:
  void rebuildSlotMetadata();

  std::vector<std::unique_ptr<IMapCardProvider>> providers_;
  std::vector<Core::Tooltips::MapCardSlotDescriptor> registered_slots_;
  uint8_t max_registered_slot_ = Core::Tooltips::BuiltinMapCardSlots::kTowns;
  uint64_t registry_epoch_ = 1u;
};

} // namespace MapEditor::Services::Tooltips
