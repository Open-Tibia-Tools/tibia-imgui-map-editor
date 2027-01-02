#pragma once

#include "Core/Tooltips/MapCardFilterSlot.h"
#include "Core/Tooltips/MapCardLodPolicy.h"
#include "Core/Tooltips/TooltipCardModel.h"
#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Domain {
class Chunk;
class ChunkedMap;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
struct ViewSettings;
} // namespace MapEditor::Services

namespace MapEditor::Services::Tooltips {

enum class MapCardInvalidation : uint32_t {
  None = 0,
  ChunkTiles = 1u << 0,    // Per-chunk content_version on active floor
  Houses = 1u << 1,        // MapEntityRegistry houses_epoch_
  Towns = 1u << 2,         // MapEntityRegistry towns_epoch_
  Waypoints = 1u << 3,     // MapEntityRegistry waypoints_epoch_
  Zones = 1u << 4,         // IZoneStore::getMutationEpoch()
  ClientCatalog = 1u << 5, // ClientDataService::getCatalogEpoch()
};

[[nodiscard]] constexpr uint32_t
operator|(MapCardInvalidation a, MapCardInvalidation b) noexcept {
  return static_cast<uint32_t>(a) | static_cast<uint32_t>(b);
}

[[nodiscard]] constexpr uint32_t
operator|(uint32_t a, MapCardInvalidation b) noexcept {
  return a | static_cast<uint32_t>(b);
}

[[nodiscard]] constexpr bool
hasInvalidationFlag(uint32_t mask, MapCardInvalidation flag) noexcept {
  return (mask & static_cast<uint32_t>(flag)) != 0u;
}

struct MapCardRuntimeFlags {
  bool is_zone_brush_active = false;
  uint32_t active_house_id = 0;
  uint16_t active_zone_id = 0;
  bool show_as_minimap = false;
};

struct MapCardRegion {
  int16_t floor = 7;
  int32_t min_x = 0;
  int32_t min_y = 0;
  int32_t max_x = 0;
  int32_t max_y = 0;

  [[nodiscard]] constexpr bool
  contains(const Domain::Position &pos) const noexcept {
    return pos.z == floor && pos.x >= min_x && pos.x <= max_x &&
           pos.y >= min_y && pos.y <= max_y;
  }

  [[nodiscard]] constexpr bool
  containsRegion(const MapCardRegion &inner) const noexcept {
    return floor == inner.floor && min_x <= inner.min_x &&
           min_y <= inner.min_y && max_x >= inner.max_x && max_y >= inner.max_y;
  }

  [[nodiscard]] constexpr bool
  operator==(const MapCardRegion &) const noexcept = default;
};

struct MapCardInteraction {
  Properties::PropertyTarget properties_target{};
  uint32_t item_server_id = 0u;
  uint32_t item_client_id = 0u;
  std::optional<Domain::Position> jump_destination{};
  std::string copy_name{};

  [[nodiscard]] bool hasPrimaryProperties() const noexcept {
    return properties_target.isValid();
  }
};

struct MapCardEntry {
  Domain::Position anchor{};
  // Must reference static-storage string (matching IMapCardProvider::id()).
  std::string_view provider_id;
  Core::Tooltips::MapCardZoomTier min_tier =
      Core::Tooltips::MapCardZoomTier::Item;
  // Deterministic bottom-to-top sort priority on the same tile:
  // Waypoint(10) < TownTemple(20) < House(30) < Zone(40) < Item/Ground(50)
  int16_t sort_priority = 0;
  uint32_t collection_order = 0;
  // Non-owning entity id used for dynamic active highlight without cache rebuild.
  uint32_t highlight_entity_id = 0;
  uint8_t filter_slot = Core::Tooltips::BuiltinMapCardSlots::kItems;
  Core::Tooltips::TooltipCardData card;
  MapCardInteraction interaction{};
};

struct MapCardCollectContext {
  const Domain::ChunkedMap &map;
  const ClientDataService *client_data = nullptr;
  const ViewSettings &view_settings;
  const MapCardRuntimeFlags &flags;
  const MapCardRegion &region;
  Core::Tooltips::MapCardZoomTier zoom_tier =
      Core::Tooltips::MapCardZoomTier::Hidden;
  std::span<Domain::Chunk *const> visible_chunks;
  std::vector<MapCardEntry> &out_cards;
};

class IMapCardProvider {
public:
  virtual ~IMapCardProvider() = default;

  [[nodiscard]] virtual std::string_view id() const noexcept = 0;
  [[nodiscard]] virtual std::span<const Core::Tooltips::MapCardSlotDescriptor>
  slotDescriptors() const noexcept {
    return {};
  }
  [[nodiscard]] virtual Core::Tooltips::MapCardZoomTier
  minZoomTier() const noexcept = 0;
  [[nodiscard]] virtual uint32_t invalidationMask() const noexcept = 0;
  [[nodiscard]] virtual bool
  isEnabled(const Domain::ChunkedMap &map, const ViewSettings &settings,
            const MapCardRuntimeFlags &flags) const noexcept = 0;

  virtual void collect(const MapCardCollectContext &ctx) const = 0;

  // Optional fast path for chunk-local providers (e.g., TileAttribute).
  virtual void collectChunk(const Domain::Chunk & /*chunk*/,
                            const MapCardCollectContext & /*ctx*/) const {}
  [[nodiscard]] virtual bool isChunkLocal() const noexcept { return false; }
  [[nodiscard]] virtual bool
  variesBetweenItemAndContainerTier() const noexcept {
    return false;
  }
};

} // namespace MapEditor::Services::Tooltips
