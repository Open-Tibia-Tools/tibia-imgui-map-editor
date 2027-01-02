#pragma once

#include "Domain/Position.h"
#include "IZoneClipboardPayload.h"
#include "IZoneDelta.h"
#include "ZoneOverlayPrimitive.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace MapEditor::Domain {

class ChunkedMap;

class IZoneStore {
public:
  virtual ~IZoneStore() = default;

  [[nodiscard]] virtual std::string_view systemId() const noexcept = 0;
  [[nodiscard]] virtual std::unique_ptr<IZoneStore> clone() const = 0;
  virtual void clear() = 0;
  [[nodiscard]] virtual bool empty() const noexcept = 0;
  [[nodiscard]] virtual uint64_t getMutationEpoch() const noexcept { return 0; }
  [[nodiscard]] virtual bool hasDataAt(const Position &pos) const noexcept = 0;
  virtual void collectOccupiedPositions(std::vector<Position> &out) const {
    (void)out;
  }
  [[nodiscard]] virtual bool hasZoneId(const Position &pos,
                                       uint16_t zone_id) const noexcept {
    (void)pos;
    (void)zone_id;
    return false;
  }

  // Clipboard / move transfer
  [[nodiscard]] virtual std::unique_ptr<IZoneClipboardPayload>
  extractClipboardPayload(std::span<const Position> positions,
                          const Position &origin) const = 0;
  virtual bool applyClipboardPayload(const IZoneClipboardPayload &payload,
                                     const Position &target_origin,
                                     bool replace_existing) = 0;
  virtual bool applyClipboardPayload(const IZoneClipboardPayload &payload,
                                     const Position &target_origin,
                                     bool replace_existing,
                                     int32_t max_x, int32_t max_y) {
    (void)max_x;
    (void)max_y;
    return applyClipboardPayload(payload, target_origin, replace_existing);
  }
  virtual size_t applyClipboardPayloadCounted(
      const IZoneClipboardPayload &payload, const Position &target_origin,
      bool replace_existing, int32_t max_x, int32_t max_y) {
    return applyClipboardPayload(payload, target_origin, replace_existing,
                                 max_x, max_y)
               ? 1u
               : 0u;
  }
  virtual void clearPositions(std::span<const Position> positions) = 0;

  // Cleanup hook (open-closed: each zone system defines its own validity rules)
  virtual size_t cleanInvalidEntries(const ChunkedMap &map) {
    (void)map;
    return 0;
  }

  // Polymorphic HistoryManager undo/redo hooks
  virtual void beginHistoryRecording() = 0;
  virtual void recordPositionsBefore(std::span<const Position> positions) = 0;
  virtual void recordMetadataBefore() = 0;
  [[nodiscard]] virtual std::unique_ptr<IZoneDelta>
  finishHistoryRecording() = 0;
  virtual void cancelHistoryRecording() = 0;

  // Generic rendering primitives
  virtual void
  collectOverlayPrimitives(int32_t min_x, int32_t min_y, int32_t max_x,
                           int32_t max_y, int16_t floor,
                           std::vector<ZoneOverlayPrimitive> &out) const = 0;
  virtual void collectOverlayPrimitivesForActiveZone(
      int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y, int16_t floor,
      uint16_t /*active_zone_id*/,
      std::vector<ZoneOverlayPrimitive> &out) const {
    collectOverlayPrimitives(min_x, min_y, max_x, max_y, floor, out);
  }
};

} // namespace MapEditor::Domain
