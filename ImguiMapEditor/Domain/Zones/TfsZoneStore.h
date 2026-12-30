#pragma once

#include "Domain/MapFormatProfile.h"
#include "IZoneStore.h"
#include "TileZoneStoreBase.h"
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace MapEditor::Domain {

class TfsZoneClipboardPayload final : public IZoneClipboardPayload {
public:
  explicit TfsZoneClipboardPayload(std::vector<RelativeZoneEntry> entries)
      : entries_(std::move(entries)) {}

  [[nodiscard]] std::string_view systemId() const noexcept override {
    return ZoneSystems::kTfs;
  }
  [[nodiscard]] std::unique_ptr<IZoneClipboardPayload> clone() const override {
    return std::make_unique<TfsZoneClipboardPayload>(entries_);
  }
  [[nodiscard]] bool empty() const noexcept override { return entries_.empty(); }
  [[nodiscard]] const std::vector<RelativeZoneEntry> &entries() const noexcept {
    return entries_;
  }

private:
  std::vector<RelativeZoneEntry> entries_;
};

class TfsZoneDelta final : public IZoneDelta {
public:
  explicit TfsZoneDelta(std::vector<TileZoneChange> changes)
      : tile_changes_(std::move(changes)) {}

  [[nodiscard]] std::string_view systemId() const noexcept override {
    return ZoneSystems::kTfs;
  }
  void applyUndo(IZoneStore &store) const override;
  void applyRedo(IZoneStore &store) const override;
  [[nodiscard]] bool changed() const noexcept override {
    return !tile_changes_.empty();
  }
  [[nodiscard]] size_t memsize() const noexcept override;
  void appendAffectedPositions(std::vector<Position> &out) const override;

private:
  std::vector<TileZoneChange> tile_changes_;
};

class TfsZoneStore final : public IZoneStore {
public:
  [[nodiscard]] std::string_view systemId() const noexcept override {
    return ZoneSystems::kTfs;
  }
  [[nodiscard]] std::unique_ptr<IZoneStore> clone() const override;
  void clear() override { index_.clear(); }
  [[nodiscard]] bool empty() const noexcept override { return index_.empty(); }
  [[nodiscard]] bool hasDataAt(const Position &pos) const noexcept override {
    return index_.hasDataAt(pos);
  }
  void collectOccupiedPositions(std::vector<Position> &out) const override {
    const auto &all = index_.allTileZones();
    out.reserve(out.size() + all.size());
    for (const auto &[pos, ids] : all) {
      if (!ids.empty()) {
        out.push_back(pos);
      }
    }
  }

  // Tile assignments (pure numeric IDs 1..65535, no names or XML sidecars)
  bool addZoneId(const Position &pos, uint16_t zone_id);
  bool removeZoneId(const Position &pos, uint16_t zone_id);
  bool setZoneIds(const Position &pos, std::span<const uint16_t> zone_ids);
  bool clearTile(const Position &pos);
  [[nodiscard]] bool hasZoneId(const Position &pos,
                               uint16_t zone_id) const noexcept override;
  [[nodiscard]] const std::vector<uint16_t> &getZoneIds(const Position &pos) const noexcept;
  [[nodiscard]] const std::set<Position> &getPositionsForZone(uint16_t zone_id) const noexcept;
  [[nodiscard]] const std::vector<CachedZoneCluster> &
  getClustersForZone(uint16_t zone_id) const;
  size_t removeZoneFromAllTiles(uint16_t zone_id);
  [[nodiscard]] size_t getTileCount(uint16_t zone_id) const noexcept;
  [[nodiscard]] std::vector<uint16_t> getUsedZoneIds() const;
  [[nodiscard]] const TileZoneStoreBase &spatialIndex() const noexcept {
    return index_;
  }

  // IZoneStore
  [[nodiscard]] std::unique_ptr<IZoneClipboardPayload>
  extractClipboardPayload(std::span<const Position> positions,
                          const Position &origin) const override;
  bool applyClipboardPayload(const IZoneClipboardPayload &payload,
                             const Position &target_origin,
                             bool replace_existing) override;
  bool applyClipboardPayload(const IZoneClipboardPayload &payload,
                             const Position &target_origin,
                             bool replace_existing,
                             int32_t max_x, int32_t max_y) override;
  size_t applyClipboardPayloadCounted(const IZoneClipboardPayload &payload,
                                      const Position &target_origin,
                                      bool replace_existing, int32_t max_x,
                                      int32_t max_y) override;
  void clearPositions(std::span<const Position> positions) override;
  size_t cleanInvalidEntries(const ChunkedMap &map) override;

  void beginHistoryRecording() override;
  void recordPositionsBefore(std::span<const Position> positions) override;
  void recordMetadataBefore() override {}
  [[nodiscard]] std::unique_ptr<IZoneDelta> finishHistoryRecording() override;
  void cancelHistoryRecording() override;

  void collectOverlayPrimitives(
      int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y, int16_t floor,
      std::vector<ZoneOverlayPrimitive> &out) const override;
  void collectOverlayPrimitivesForActiveZone(
      int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y, int16_t floor,
      uint16_t active_zone_id,
      std::vector<ZoneOverlayPrimitive> &out) const override;

private:
  TileZoneStoreBase index_;
  bool recording_ = false;
  std::unordered_map<Position, std::vector<uint16_t>> recorded_positions_;

  mutable std::vector<std::pair<Position, const std::vector<uint16_t> *>>
      visible_scratch_;
  mutable std::unordered_set<uint16_t> visible_zones_scratch_;
  mutable std::unordered_set<Position> emitted_label_anchors_scratch_;
};

} // namespace MapEditor::Domain
