#pragma once

#include "Domain/Position.h"
#include "Domain/Zones/IZoneStore.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
struct EffectiveFormatRules;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::IO {

class NodeFileWriteHandle;

enum class ProbeConfidence : uint8_t {
  None = 0,
  SidecarAutoDetected = 1,
  DeclaredInHeader = 2,
  ExplicitInOtbm = 3
};

struct ZoneProbeContext {
  std::filesystem::path otbm_path;
  std::string stem;
  uint32_t otbm_version = 0;
  std::string header_zone_file;
  bool saw_canary_tile_zones = false;
  bool saw_tfs_tile_zones = false;
  std::vector<std::string> seen_custom_zone_systems;
  std::vector<std::string> *warnings = nullptr;
};

class IZoneCodec {
public:
  virtual ~IZoneCodec() = default;

  [[nodiscard]] virtual std::string_view systemId() const noexcept = 0;
  [[nodiscard]] virtual std::string_view displayName() const noexcept = 0;
  [[nodiscard]] virtual int priority() const noexcept = 0;
  [[nodiscard]] virtual std::unique_ptr<Domain::IZoneStore>
  createEmptyStore() const = 0;

  [[nodiscard]] virtual bool
  isAllowedBy(const Domain::EffectiveFormatRules &rules) const noexcept {
    (void)rules;
    return true;
  }

  [[nodiscard]] virtual bool
  isHeaderExtAllowedBy(const Domain::EffectiveFormatRules &rules) const noexcept {
    return isAllowedBy(rules);
  }

  [[nodiscard]] virtual bool allowsDiskAutoProbe() const noexcept {
    return true;
  }

  [[nodiscard]] virtual bool
  allowsTileFlagBy(const Domain::EffectiveFormatRules &rules) const noexcept {
    return isAllowedBy(rules);
  }

  [[nodiscard]] virtual ProbeConfidence
  probe(const ZoneProbeContext &ctx,
        std::string *out_sidecar_rel = nullptr) const = 0;

  [[nodiscard]] virtual bool
  handlesOtbmTileNode(uint8_t node_type) const noexcept {
    (void)node_type;
    return false;
  }

  virtual bool readOtbmTileExtension(uint8_t node_type,
                                     std::span<const uint8_t> payload,
                                     const Domain::Position &pos,
                                     Domain::IZoneStore &store,
                                     std::vector<std::string> &warnings,
                                     std::string &error) const {
    (void)node_type;
    (void)payload;
    (void)pos;
    (void)store;
    (void)warnings;
    (void)error;
    return false;
  }

  virtual bool writeOtbmHeaderAttrs(
      NodeFileWriteHandle &writer, const Domain::ChunkedMap &map,
      const std::filesystem::path &otbm_path,
      std::vector<std::string> &warnings,
      std::optional<std::string_view> sidecar_override = std::nullopt) const {
    (void)writer;
    (void)map;
    (void)otbm_path;
    (void)warnings;
    (void)sidecar_override;
    return false;
  }

  // Bitmask of OTBM_ATTR_TILE_FLAGS bits owned by this codec (0 if none).
  [[nodiscard]] virtual uint32_t handledTileFlagMask() const noexcept {
    return 0u;
  }

  // Decode trailing bytes following the uint32_t tile flags when
  // (tile_flags & handledTileFlagMask()) != 0. Advances `offset` over
  // consumed bytes and appends decoded zone IDs to `out_zone_ids`.
  // Returns false on truncated/malformed trailing payload.
  virtual bool readOtbmTileFlagTrailingBytes(
      uint32_t tile_flags, std::span<const uint8_t> payload, size_t &offset,
      const Domain::Position &pos, std::vector<uint16_t> &out_zone_ids,
      std::vector<std::string> &warnings) const {
    (void)tile_flags;
    (void)payload;
    (void)offset;
    (void)pos;
    (void)out_zone_ids;
    (void)warnings;
    return true;
  }

  // Apply decoded tile-flag zone IDs (collected on worker threads by
  // readOtbmTileFlagTrailingBytes) into this codec's store during merge.
  virtual void applyTileFlagZoneIds(const Domain::Position &pos,
                                    std::span<const uint16_t> zone_ids,
                                    Domain::IZoneStore &store) const {
    (void)pos;
    (void)zone_ids;
    (void)store;
  }

  [[nodiscard]] virtual uint32_t
  tileFlagMaskFor(const Domain::Position &pos,
                  const Domain::IZoneStore &store) const noexcept {
    (void)pos;
    (void)store;
    return 0;
  }

  virtual void
  writeOtbmTileFlagTrailingBytes(NodeFileWriteHandle &writer,
                                 const Domain::Position &pos,
                                 const Domain::IZoneStore &store) const {
    (void)writer;
    (void)pos;
    (void)store;
  }

  virtual void writeOtbmTileExtension(NodeFileWriteHandle &writer,
                                      const Domain::Position &pos,
                                      const Domain::Tile &tile,
                                      const Domain::IZoneStore &store,
                                      uint32_t otbm_version,
                                      size_t &non_v5_zone_tiles,
                                      size_t &truncated_zone_tiles) const {
    (void)writer;
    (void)pos;
    (void)tile;
    (void)store;
    (void)otbm_version;
    (void)non_v5_zone_tiles;
    (void)truncated_zone_tiles;
  }

  virtual bool readSidecar(const std::filesystem::path &map_dir,
                           const std::string &stem, Domain::ChunkedMap &map,
                           Domain::IZoneStore &store,
                           std::vector<std::string> &warnings) const {
    (void)map_dir;
    (void)stem;
    (void)map;
    (void)store;
    (void)warnings;
    return true;
  }

  // Returns true if a sidecar file was actually produced at out_path_rel.
  virtual bool wantsSidecarWrite(const Domain::ChunkedMap &map,
                                 const Domain::IZoneStore &store) const {
    (void)map;
    (void)store;
    return false;
  }

  virtual std::string defaultSidecarFilename(const std::string &stem) const {
    (void)stem;
    return {};
  }

  virtual bool writeSidecar(
      const std::filesystem::path &target_path, const Domain::ChunkedMap &map,
      const Domain::IZoneStore &store, std::string &error_out,
      const std::function<bool()> &is_cancelled = nullptr) const {
    (void)target_path;
    (void)map;
    (void)store;
    (void)error_out;
    (void)is_cancelled;
    return true;
  }
};

} // namespace MapEditor::IO
