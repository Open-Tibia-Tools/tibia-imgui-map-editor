#pragma once

#include "Domain/Position.h"
#include "Domain/Zones/IZoneStore.h"
#include "IO/Zones/IZoneCodec.h"
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace MapFormatTestMock {

inline constexpr std::string_view kRectSystemId = "mock_rect";

struct RectZone {
  uint16_t id = 0;
  MapEditor::Domain::Position min_pos;
  MapEditor::Domain::Position max_pos;

  bool contains(const MapEditor::Domain::Position &p) const noexcept {
    return p.z >= min_pos.z && p.z <= max_pos.z && p.x >= min_pos.x &&
           p.x <= max_pos.x && p.y >= min_pos.y && p.y <= max_pos.y;
  }
  bool operator==(const RectZone &) const = default;
};

class MockRectClipboardPayload final
    : public MapEditor::Domain::IZoneClipboardPayload {
public:
  explicit MockRectClipboardPayload(std::vector<RectZone> rel_rects)
      : rel_rects_(std::move(rel_rects)) {}

  [[nodiscard]] std::string_view systemId() const noexcept override {
    return kRectSystemId;
  }
  [[nodiscard]] std::unique_ptr<IZoneClipboardPayload> clone() const override {
    return std::make_unique<MockRectClipboardPayload>(rel_rects_);
  }
  [[nodiscard]] bool empty() const noexcept override {
    return rel_rects_.empty();
  }
  [[nodiscard]] const std::vector<RectZone> &rects() const noexcept {
    return rel_rects_;
  }

private:
  std::vector<RectZone> rel_rects_;
};

class MockRectZoneDelta final : public MapEditor::Domain::IZoneDelta {
public:
  MockRectZoneDelta(std::vector<RectZone> before, std::vector<RectZone> after)
      : before_(std::move(before)), after_(std::move(after)) {}

  [[nodiscard]] std::string_view systemId() const noexcept override {
    return kRectSystemId;
  }
  void applyUndo(MapEditor::Domain::IZoneStore &store) const override;
  void applyRedo(MapEditor::Domain::IZoneStore &store) const override;
  [[nodiscard]] bool changed() const noexcept override {
    return before_ != after_;
  }
  [[nodiscard]] size_t memsize() const noexcept override {
    return (before_.size() + after_.size()) * sizeof(RectZone);
  }
  void appendAffectedPositions(
      std::vector<MapEditor::Domain::Position> &out) const override {
    for (const auto &r : before_) {
      out.push_back(r.min_pos);
    }
    for (const auto &r : after_) {
      out.push_back(r.min_pos);
    }
  }

private:
  std::vector<RectZone> before_;
  std::vector<RectZone> after_;
};

// Structurally different zone store: pure 3D bounding boxes, zero per-tile map.
class MockRectZoneStore final : public MapEditor::Domain::IZoneStore {
public:
  [[nodiscard]] std::string_view systemId() const noexcept override {
    return kRectSystemId;
  }
  [[nodiscard]] std::unique_ptr<IZoneStore> clone() const override {
    auto copy = std::make_unique<MockRectZoneStore>();
    copy->rects_ = rects_;
    return copy;
  }
  void clear() override { rects_.clear(); }
  [[nodiscard]] bool empty() const noexcept override { return rects_.empty(); }
  [[nodiscard]] bool
  hasDataAt(const MapEditor::Domain::Position &pos) const noexcept override {
    for (const auto &r : rects_) {
      if (r.contains(pos)) {
        return true;
      }
    }
    return false;
  }

  void addRect(const RectZone &r) { rects_.push_back(r); }
  void setRects(std::vector<RectZone> r) { rects_ = std::move(r); }
  [[nodiscard]] const std::vector<RectZone> &rects() const noexcept {
    return rects_;
  }

  [[nodiscard]] std::unique_ptr<MapEditor::Domain::IZoneClipboardPayload>
  extractClipboardPayload(
      std::span<const MapEditor::Domain::Position> positions,
      const MapEditor::Domain::Position &origin) const override {
    std::vector<RectZone> copied;
    for (const auto &r : rects_) {
      bool hit = false;
      for (const auto &p : positions) {
        if (r.contains(p)) {
          hit = true;
          break;
        }
      }
      if (hit) {
        copied.push_back(RectZone{
            r.id,
            {r.min_pos.x - origin.x, r.min_pos.y - origin.y,
             static_cast<int16_t>(r.min_pos.z - origin.z)},
            {r.max_pos.x - origin.x, r.max_pos.y - origin.y,
             static_cast<int16_t>(r.max_pos.z - origin.z)}});
      }
    }
    return std::make_unique<MockRectClipboardPayload>(std::move(copied));
  }

  bool applyClipboardPayload(
      const MapEditor::Domain::IZoneClipboardPayload &payload,
      const MapEditor::Domain::Position &target_origin,
      bool replace_existing) override {
    if (payload.systemId() != kRectSystemId) {
      return false; // Cross-system payloads safely ignored
    }
    const auto &mp = static_cast<const MockRectClipboardPayload &>(payload);
    for (const auto &rel : mp.rects()) {
      RectZone world{rel.id,
                     {target_origin.x + rel.min_pos.x,
                      target_origin.y + rel.min_pos.y,
                      static_cast<int16_t>(target_origin.z + rel.min_pos.z)},
                     {target_origin.x + rel.max_pos.x,
                      target_origin.y + rel.max_pos.y,
                      static_cast<int16_t>(target_origin.z + rel.max_pos.z)}};
      if (replace_existing) {
        rects_.erase(std::remove_if(rects_.begin(), rects_.end(),
                                    [&](const RectZone &e) {
                                      return e.min_pos == world.min_pos &&
                                             e.max_pos == world.max_pos;
                                    }),
                     rects_.end());
      }
      rects_.push_back(world);
    }
    return true;
  }

  void clearPositions(
      std::span<const MapEditor::Domain::Position> positions) override {
    rects_.erase(std::remove_if(rects_.begin(), rects_.end(),
                                [&](const RectZone &r) {
                                  for (const auto &p : positions) {
                                    if (r.contains(p)) {
                                      return true;
                                    }
                                  }
                                  return false;
                                }),
                 rects_.end());
  }

  void beginHistoryRecording() override {
    recording_ = true;
    before_ = rects_;
  }
  void recordPositionsBefore(
      std::span<const MapEditor::Domain::Position> /*positions*/) override {}
  void recordMetadataBefore() override {}
  [[nodiscard]] std::unique_ptr<MapEditor::Domain::IZoneDelta>
  finishHistoryRecording() override {
    if (!recording_) {
      return nullptr;
    }
    recording_ = false;
    auto delta = std::make_unique<MockRectZoneDelta>(std::move(before_), rects_);
    before_.clear();
    return delta->changed() ? std::move(delta) : nullptr;
  }
  void cancelHistoryRecording() override {
    recording_ = false;
    before_.clear();
  }

  void collectOverlayPrimitives(
      int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y, int16_t floor,
      std::vector<MapEditor::Domain::ZoneOverlayPrimitive> &out) const override {
    for (const auto &r : rects_) {
      if (floor < r.min_pos.z || floor > r.max_pos.z) {
        continue;
      }
      if (r.max_pos.x < min_x || r.min_pos.x > max_x || r.max_pos.y < min_y ||
          r.min_pos.y > max_y) {
        continue;
      }
      out.emplace_back(MapEditor::Domain::RectRegionOverlayPrimitive{
          r.min_pos, r.max_pos, 40, 180, 220, 72,
          "rect:" + std::to_string(r.id)});
    }
  }

private:
  std::vector<RectZone> rects_;
  bool recording_ = false;
  std::vector<RectZone> before_;
};

inline void MockRectZoneDelta::applyUndo(
    MapEditor::Domain::IZoneStore &store) const {
  if (store.systemId() == kRectSystemId) {
    static_cast<MockRectZoneStore &>(store).setRects(before_);
  }
}

inline void MockRectZoneDelta::applyRedo(
    MapEditor::Domain::IZoneStore &store) const {
  if (store.systemId() == kRectSystemId) {
    static_cast<MockRectZoneStore &>(store).setRects(after_);
  }
}

class MockRectZoneCodec final : public MapEditor::IO::IZoneCodec {
public:
  [[nodiscard]] std::string_view systemId() const noexcept override {
    return kRectSystemId;
  }
  [[nodiscard]] std::string_view displayName() const noexcept override {
    return "Mock Rect Zones";
  }
  [[nodiscard]] int priority() const noexcept override { return 10; }
  [[nodiscard]] std::unique_ptr<MapEditor::Domain::IZoneStore>
  createEmptyStore() const override {
    return std::make_unique<MockRectZoneStore>();
  }

  [[nodiscard]] MapEditor::IO::ProbeConfidence
  probe(const MapEditor::IO::ZoneProbeContext &ctx,
        std::string *out_sidecar_rel) const override {
    const std::string rel = defaultSidecarFilename(ctx.stem);
    std::error_code ec;
    if (!ctx.stem.empty() &&
        std::filesystem::is_regular_file(ctx.otbm_path.parent_path() / rel, ec)) {
      if (out_sidecar_rel) {
        *out_sidecar_rel = rel;
      }
      return MapEditor::IO::ProbeConfidence::SidecarAutoDetected;
    }
    return MapEditor::IO::ProbeConfidence::None;
  }

  bool readSidecar(const std::filesystem::path &map_dir,
                   const std::string &stem,
                   MapEditor::Domain::ChunkedMap & /*map*/,
                   MapEditor::Domain::IZoneStore &store,
                   std::vector<std::string> & /*warnings*/) const override {
    if (store.systemId() != kRectSystemId) {
      return false;
    }
    std::ifstream in(map_dir / defaultSidecarFilename(stem));
    if (!in.is_open()) {
      return false;
    }
    auto &rs = static_cast<MockRectZoneStore &>(store);
    std::vector<RectZone> loaded;
    std::string line;
    while (std::getline(in, line)) {
      std::istringstream iss(line);
      RectZone r;
      if (iss >> r.id >> r.min_pos.x >> r.min_pos.y >> r.min_pos.z >>
          r.max_pos.x >> r.max_pos.y >> r.max_pos.z) {
        loaded.push_back(r);
      }
    }
    rs.setRects(std::move(loaded));
    return true;
  }

  bool wantsSidecarWrite(
      const MapEditor::Domain::ChunkedMap & /*map*/,
      const MapEditor::Domain::IZoneStore &store) const override {
    return !store.empty();
  }

  std::string defaultSidecarFilename(const std::string &stem) const override {
    return stem + "-rectzones.txt";
  }

  bool writeSidecar(
      const std::filesystem::path &target_path,
      const MapEditor::Domain::ChunkedMap & /*map*/,
      const MapEditor::Domain::IZoneStore &store, std::string &error_out,
      const std::function<bool()> &is_cancelled = nullptr) const override {
    if (is_cancelled && is_cancelled()) {
      error_out = "Cancelled";
      return false;
    }
    std::ofstream out(target_path, std::ios::trunc);
    if (!out.is_open()) {
      error_out = "Failed to open rect sidecar";
      return false;
    }
    const auto &rs = static_cast<const MockRectZoneStore &>(store);
    for (const auto &r : rs.rects()) {
      out << r.id << ' ' << r.min_pos.x << ' ' << r.min_pos.y << ' '
          << r.min_pos.z << ' ' << r.max_pos.x << ' ' << r.max_pos.y << ' '
          << r.max_pos.z << '\n';
    }
    return out.good();
  }
};

} // namespace MapFormatTestMock
