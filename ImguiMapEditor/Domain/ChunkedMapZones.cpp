#include "ChunkedMap.h"
#include "Zones/CanaryZoneStore.h"
#include "Zones/TfsZoneStore.h"

namespace MapEditor::Domain {

void ChunkedMap::setZoneStore(std::unique_ptr<IZoneStore> store) {
  zone_store_ = std::move(store);
  if (zone_store_) {
    format_profile_.zone_system_id = std::string(zone_store_->systemId());
  } else {
    format_profile_.zone_system_id.clear();
  }
  markChanged();
}

void ChunkedMap::ensureZoneStoreForProfile(const ZoneStoreFactory &factory) {
  const auto &target_id = format_profile_.zone_system_id;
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

CanaryZoneStore *ChunkedMap::getCanaryZoneStore() noexcept {
  return (zone_store_ && zone_store_->systemId() == ZoneSystems::kCanary)
             ? static_cast<CanaryZoneStore *>(zone_store_.get())
             : nullptr;
}

const CanaryZoneStore *ChunkedMap::getCanaryZoneStore() const noexcept {
  return (zone_store_ && zone_store_->systemId() == ZoneSystems::kCanary)
             ? static_cast<const CanaryZoneStore *>(zone_store_.get())
             : nullptr;
}

TfsZoneStore *ChunkedMap::getTfsZoneStore() noexcept {
  return (zone_store_ && zone_store_->systemId() == ZoneSystems::kTfs)
             ? static_cast<TfsZoneStore *>(zone_store_.get())
             : nullptr;
}

const TfsZoneStore *ChunkedMap::getTfsZoneStore() const noexcept {
  return (zone_store_ && zone_store_->systemId() == ZoneSystems::kTfs)
             ? static_cast<const TfsZoneStore *>(zone_store_.get())
             : nullptr;
}

void ChunkedMap::addZone(uint16_t id, const std::string &name) {
  if (id == 0 || name.empty()) {
    return;
  }
  auto *canary = getCanaryZoneStore();
  if (!canary) {
    auto created = std::make_unique<CanaryZoneStore>();
    canary = created.get();
    zone_store_ = std::move(created);
    format_profile_.zone_system_id = std::string(ZoneSystems::kCanary);
  }
  canary->addZone(id, name);
  markChanged();
}

void ChunkedMap::removeZone(uint16_t id) {
  if (auto *canary = getCanaryZoneStore(); canary && canary->removeZone(id)) {
    markChanged();
  }
}

std::string ChunkedMap::getZoneName(uint16_t id) const {
  const auto *canary = getCanaryZoneStore();
  return canary ? canary->getZoneName(id) : std::string{};
}

const std::unordered_map<uint16_t, std::string> &ChunkedMap::getZones() const {
  static const std::unordered_map<uint16_t, std::string> kEmpty;
  const auto *canary = getCanaryZoneStore();
  return canary ? canary->getZones() : kEmpty;
}

void ChunkedMap::clearZones() {
  if (auto *canary = getCanaryZoneStore(); canary && !canary->empty()) {
    canary->clear();
    markChanged();
  }
}

} // namespace MapEditor::Domain
