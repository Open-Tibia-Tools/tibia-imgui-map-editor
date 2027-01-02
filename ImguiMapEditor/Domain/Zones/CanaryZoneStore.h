#pragma once

#include "Domain/MapFormatProfile.h"
#include "IZoneStore.h"
#include "TileZoneStoreBase.h"
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace MapEditor::Domain {

class CanaryZoneClipboardPayload final : public IZoneClipboardPayload {
public:
  explicit CanaryZoneClipboardPayload(
      std::vector<RelativeZoneEntry> entries,
      std::unordered_map<uint16_t, std::string> definitions = {})
      : entries_(std::move(entries)), definitions_(std::move(definitions)) {}

  [[nodiscard]] std::string_view systemId() const noexcept override {
    return ZoneSystems::kCanary;
  }
  [[nodiscard]] std::unique_ptr<IZoneClipboardPayload> clone() const override {
    return std::make_unique<CanaryZoneClipboardPayload>(entries_, definitions_);
  }
  [[nodiscard]] bool empty() const noexcept override { return entries_.empty(); }
  [[nodiscard]] const std::vector<RelativeZoneEntry> &entries() const noexcept {
    return entries_;
  }
  [[nodiscard]] const std::unordered_map<uint16_t, std::string> &
  definitions() const noexcept {
    return definitions_;
  }

private:
  std::vector<RelativeZoneEntry> entries_;
  std::unordered_map<uint16_t, std::string> definitions_;
};

class CanaryZoneDelta final : public IZoneDelta {
public:
  CanaryZoneDelta(
      std::vector<TileZoneChange> tile_changes,
      std::optional<std::unordered_map<uint16_t, std::string>> before_defs,
      std::optional<std::unordered_map<uint16_t, std::string>> after_defs)
      : tile_changes_(std::move(tile_changes)),
        before_defs_(std::move(before_defs)),
        after_defs_(std::move(after_defs)) {}

  [[nodiscard]] std::string_view systemId() const noexcept override {
    return ZoneSystems::kCanary;
  }
  void applyUndo(IZoneStore &store) const override;
  void applyRedo(IZoneStore &store) const override;
  [[nodiscard]] bool changed() const noexcept override;
  [[nodiscard]] size_t memsize() const noexcept override;
  void appendAffectedPositions(std::vector<Position> &out) const override;

private:
  std::vector<TileZoneChange> tile_changes_;
  std::optional<std::unordered_map<uint16_t, std::string>> before_defs_;
  std::optional<std::unordered_map<uint16_t, std::string>> after_defs_;
};

class CanaryZoneStore final : public IZoneStore {
public:
  [[nodiscard]] std::string_view systemId() const noexcept override {
    return ZoneSystems::kCanary;
  }
  [[nodiscard]] std::unique_ptr<IZoneStore> clone() const override;
  void clear() override;
  [[nodiscard]] bool empty() const noexcept override;
  [[nodiscard]] uint64_t getMutationEpoch() const noexcept override {
    return index_.getMutationEpoch() + defs_epoch_;
  }
  [[nodiscard]] bool hasDataAt(const Position &pos) const noexcept override;
  void collectOccupiedPositions(std::vector<Position> &out) const override {
    const auto &all = index_.allTileZones();
    out.reserve(out.size() + all.size());
    for (const auto &[pos, ids] : all) {
      if (!ids.empty()) {
        out.push_back(pos);
      }
    }
  }

  // Named zone definitions
  void addZone(uint16_t id, const std::string &name);
  uint16_t createZone(const std::string &name);
  bool renameZone(uint16_t id, const std::string &new_name);
  bool removeZone(uint16_t id);
  [[nodiscard]] std::string getZoneName(uint16_t id) const;
  [[nodiscard]] uint16_t findZoneIdByName(std::string_view name) const;
  [[nodiscard]] const std::unordered_map<uint16_t, std::string> &
  getZones() const noexcept {
    return zones_;
  }
  void setDefinitions(std::unordered_map<uint16_t, std::string> defs);

  // Tile assignments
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
  void recordMetadataBefore() override;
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
  bool applyClipboardPayloadImpl(const IZoneClipboardPayload &payload,
                                 const Position &target_origin,
                                 bool replace_existing, int32_t max_x,
                                 int32_t max_y, size_t *out_mutated_tiles);

  TileZoneStoreBase index_;
  std::unordered_map<uint16_t, std::string> zones_;
  uint64_t defs_epoch_ = 1u;

  bool recording_ = false;
  std::unordered_map<Position, std::vector<uint16_t>> recorded_positions_;
  std::optional<std::unordered_map<uint16_t, std::string>> recorded_defs_;

  mutable std::vector<std::pair<Position, const std::vector<uint16_t> *>>
      visible_scratch_;
};

} // namespace MapEditor::Domain
