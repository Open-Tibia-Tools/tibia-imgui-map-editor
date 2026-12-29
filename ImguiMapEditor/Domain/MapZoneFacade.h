#pragma once

#include "MapFormatProfile.h"
#include "Zones/IZoneStore.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

namespace MapEditor::Domain {

class CanaryZoneStore;
class TfsZoneStore;

/**
 * Owns a map's pluggable IZoneStore instance, synchronizes it with the active
 * MapFormatProfile, and exposes typed Canary/TFS accessors and Canary zone
 * convenience helpers.
 */
class MapZoneFacade {
public:
  using ZoneStoreFactory =
      std::function<std::unique_ptr<IZoneStore>(std::string_view)>;

  MapZoneFacade() = default;
  ~MapZoneFacade() = default;
  MapZoneFacade(const MapZoneFacade &) = delete;
  MapZoneFacade &operator=(const MapZoneFacade &) = delete;
  MapZoneFacade(MapZoneFacade &&) noexcept = default;
  MapZoneFacade &operator=(MapZoneFacade &&) noexcept = default;

  void clear() noexcept { zone_store_.reset(); }
  [[nodiscard]] MapZoneFacade clone() const;

  [[nodiscard]] IZoneStore *getStore() noexcept { return zone_store_.get(); }
  [[nodiscard]] const IZoneStore *getStore() const noexcept {
    return zone_store_.get();
  }
  void setStore(std::unique_ptr<IZoneStore> store, MapFormatProfile &profile);
  void ensureStoreForProfile(const MapFormatProfile &profile,
                             const ZoneStoreFactory &factory = {});

  [[nodiscard]] CanaryZoneStore *getCanaryStore() noexcept;
  [[nodiscard]] const CanaryZoneStore *getCanaryStore() const noexcept;
  [[nodiscard]] TfsZoneStore *getTfsStore() noexcept;
  [[nodiscard]] const TfsZoneStore *getTfsStore() const noexcept;

  [[nodiscard]] bool addZone(uint16_t id, const std::string &name,
                             MapFormatProfile &profile);
  [[nodiscard]] bool removeZone(uint16_t id);
  [[nodiscard]] std::string getZoneName(uint16_t id) const;
  [[nodiscard]] const std::unordered_map<uint16_t, std::string> &
  getZones() const;

private:
  std::unique_ptr<IZoneStore> zone_store_;
};

} // namespace MapEditor::Domain
