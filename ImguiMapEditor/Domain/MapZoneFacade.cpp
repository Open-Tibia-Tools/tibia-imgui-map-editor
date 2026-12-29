#include "MapZoneFacade.h"

#include "Zones/CanaryZoneStore.h"
#include "Zones/TfsZoneStore.h"
#include <utility>

namespace MapEditor::Domain {

MapZoneFacade MapZoneFacade::clone() const {
  MapZoneFacade cloned;
  if (zone_store_) {
    cloned.zone_store_ = zone_store_->clone();
  }
  return cloned;
}

void MapZoneFacade::setStore(std::unique_ptr<IZoneStore> store,
                             MapFormatProfile &profile) {
  zone_store_ = std::move(store);
  if (zone_store_) {
    profile.zone_system_id = std::string(zone_store_->systemId());
  } else {
    profile.zone_system_id.clear();
  }
}

void MapZoneFacade::ensureStoreForProfile(const MapFormatProfile &profile,
                                          const ZoneStoreFactory &factory) {
  const auto &target_id = profile.zone_system_id;
  if (target_id.empty()) {
    if (zone_store_ && zone_store_->empty()) {
      zone_store_.reset();
    }
    return;
  }
  if (zone_store_ && zone_store_->systemId() == target_id) {
    return;
  }
  if (!zone_store_ || zone_store_->empty()) {
    if (factory) {
      if (auto created = factory(target_id)) {
        zone_store_ = std::move(created);
        return;
      }
    }
    if (target_id == ZoneSystems::kTfs) {
      zone_store_ = std::make_unique<TfsZoneStore>();
    } else if (target_id == ZoneSystems::kCanary) {
      zone_store_ = std::make_unique<CanaryZoneStore>();
    }
  }
}

CanaryZoneStore *MapZoneFacade::getCanaryStore() noexcept {
  return (zone_store_ && zone_store_->systemId() == ZoneSystems::kCanary)
             ? static_cast<CanaryZoneStore *>(zone_store_.get())
             : nullptr;
}

const CanaryZoneStore *MapZoneFacade::getCanaryStore() const noexcept {
  return (zone_store_ && zone_store_->systemId() == ZoneSystems::kCanary)
             ? static_cast<const CanaryZoneStore *>(zone_store_.get())
             : nullptr;
}

TfsZoneStore *MapZoneFacade::getTfsStore() noexcept {
  return (zone_store_ && zone_store_->systemId() == ZoneSystems::kTfs)
             ? static_cast<TfsZoneStore *>(zone_store_.get())
             : nullptr;
}

const TfsZoneStore *MapZoneFacade::getTfsStore() const noexcept {
  return (zone_store_ && zone_store_->systemId() == ZoneSystems::kTfs)
             ? static_cast<const TfsZoneStore *>(zone_store_.get())
             : nullptr;
}

bool MapZoneFacade::addZone(uint16_t id, const std::string &name,
                            MapFormatProfile &profile) {
  if (id == 0 || name.empty()) {
    return false;
  }
  auto *canary = getCanaryStore();
  if (!canary) {
    auto created = std::make_unique<CanaryZoneStore>();
    canary = created.get();
    zone_store_ = std::move(created);
    profile.zone_system_id = std::string(ZoneSystems::kCanary);
  }
  canary->addZone(id, name);
  return true;
}

bool MapZoneFacade::removeZone(uint16_t id) {
  auto *canary = getCanaryStore();
  return canary && canary->removeZone(id);
}

std::string MapZoneFacade::getZoneName(uint16_t id) const {
  const auto *canary = getCanaryStore();
  return canary ? canary->getZoneName(id) : std::string{};
}

const std::unordered_map<uint16_t, std::string> &
MapZoneFacade::getZones() const {
  static const std::unordered_map<uint16_t, std::string> kEmpty;
  const auto *canary = getCanaryStore();
  return canary ? canary->getZones() : kEmpty;
}

} // namespace MapEditor::Domain
