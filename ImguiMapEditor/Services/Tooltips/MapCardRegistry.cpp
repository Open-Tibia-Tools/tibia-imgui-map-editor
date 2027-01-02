#include "Services/Tooltips/MapCardRegistry.h"

#include "Core/Tooltips/MapCardLodPolicy.h"
#include "Services/Tooltips/Providers/HouseCardProvider.h"
#include "Services/Tooltips/Providers/TileAttributeCardProvider.h"
#include "Services/Tooltips/Providers/TownTempleCardProvider.h"
#include "Services/Tooltips/Providers/WaypointCardProvider.h"
#include "Services/Tooltips/Providers/ZoneCardProvider.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <utility>

namespace MapEditor::Services::Tooltips {

void MapCardRegistry::rebuildSlotMetadata() {
  registered_slots_.clear();
  uint8_t max_slot = Core::Tooltips::BuiltinMapCardSlots::kTowns;
  for (const auto &provider : providers_) {
    if (!provider) {
      continue;
    }
    for (const auto &desc : provider->slotDescriptors()) {
      if (desc.slot < Core::Tooltips::kMinMapCardSlot ||
          desc.slot > Core::Tooltips::kMaxMapCardSlot) {
        continue;
      }
      auto existing = std::ranges::find_if(
          registered_slots_,
          [slot = desc.slot](const Core::Tooltips::MapCardSlotDescriptor &d) {
            return d.slot == slot;
          });
      if (existing != registered_slots_.end()) {
        *existing = desc;
      } else {
        registered_slots_.push_back(desc);
      }
      if (desc.slot > max_slot) {
        max_slot = desc.slot;
      }
    }
  }
  std::sort(registered_slots_.begin(), registered_slots_.end(),
            [](const Core::Tooltips::MapCardSlotDescriptor &a,
               const Core::Tooltips::MapCardSlotDescriptor &b) {
              return a.slot < b.slot;
            });
  max_registered_slot_ = max_slot;
}

void MapCardRegistry::registerProvider(
    std::unique_ptr<IMapCardProvider> provider) {
  if (!provider) {
    return;
  }
  const std::string_view new_id = provider->id();
  auto it = std::ranges::find_if(
      providers_, [new_id](const std::unique_ptr<IMapCardProvider> &existing) {
        return existing && existing->id() == new_id;
      });
  if (it != providers_.end()) {
    *it = std::move(provider);
  } else {
    providers_.push_back(std::move(provider));
  }
  rebuildSlotMetadata();
  ++registry_epoch_;
}

const IMapCardProvider *
MapCardRegistry::findProvider(std::string_view id) const noexcept {
  for (const auto &provider : providers_) {
    if (provider && provider->id() == id) {
      return provider.get();
    }
  }
  return nullptr;
}

uint64_t MapCardRegistry::computeEnabledMask(
    const Domain::ChunkedMap &map, const ViewSettings &settings,
    const MapCardRuntimeFlags &flags,
    Core::Tooltips::MapCardZoomTier zoom_tier) const noexcept {
  if (!settings.show_tooltips || flags.show_as_minimap ||
      zoom_tier == Core::Tooltips::MapCardZoomTier::Hidden) {
    return 0u;
  }
  uint64_t mask = 0u;
  const size_t limit = std::min<size_t>(providers_.size(), 64u);
  for (size_t i = 0u; i < limit; ++i) {
    const auto &provider = providers_[i];
    if (!provider) {
      continue;
    }
    if (!Core::Tooltips::isMapCardTierVisible(zoom_tier,
                                              provider->minZoomTier())) {
      continue;
    }
    if (provider->isEnabled(map, settings, flags)) {
      mask |= (uint64_t{1} << i);
    }
  }
  return mask;
}

MapCardRegistry MapCardRegistry::createDefaults() {
  MapCardRegistry registry;
  registry.registerProvider(std::make_unique<WaypointCardProvider>());
  registry.registerProvider(std::make_unique<TownTempleCardProvider>());
  registry.registerProvider(std::make_unique<HouseCardProvider>());
  registry.registerProvider(std::make_unique<ZoneCardProvider>());
  registry.registerProvider(std::make_unique<TileAttributeCardProvider>());
  return registry;
}

} // namespace MapEditor::Services::Tooltips
