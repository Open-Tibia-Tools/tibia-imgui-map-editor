#pragma once

#include "IZoneCodec.h"

namespace MapEditor::Domain {
class CanaryZoneStore;
}

namespace MapEditor::IO {

class CanaryZoneCodec final : public IZoneCodec {
public:
  [[nodiscard]] std::string_view systemId() const noexcept override;
  [[nodiscard]] std::string_view displayName() const noexcept override;
  [[nodiscard]] int priority() const noexcept override { return 100; }
  [[nodiscard]] std::unique_ptr<Domain::IZoneStore>
  createEmptyStore() const override;

  [[nodiscard]] bool
  isAllowedBy(const Domain::EffectiveFormatRules &rules) const noexcept override;
  [[nodiscard]] bool
  isHeaderExtAllowedBy(const Domain::EffectiveFormatRules &rules) const noexcept override;
  [[nodiscard]] bool allowsDiskAutoProbe() const noexcept override;
  [[nodiscard]] bool
  allowsTileFlagBy(const Domain::EffectiveFormatRules &rules) const noexcept override;

  [[nodiscard]] ProbeConfidence
  probe(const ZoneProbeContext &ctx,
        std::string *out_sidecar_rel = nullptr) const override;

  [[nodiscard]] bool
  handlesOtbmTileNode(uint8_t node_type) const noexcept override;

  bool readOtbmTileExtension(uint8_t node_type,
                             std::span<const uint8_t> payload,
                             const Domain::Position &pos,
                             Domain::IZoneStore &store,
                             std::vector<std::string> &warnings,
                             std::string &error) const override;

  bool writeOtbmHeaderAttrs(
      NodeFileWriteHandle &writer, const Domain::ChunkedMap &map,
      const std::filesystem::path &otbm_path,
      std::vector<std::string> &warnings,
      std::optional<std::string_view> sidecar_override = std::nullopt) const override;

  void writeOtbmTileExtension(NodeFileWriteHandle &writer,
                              const Domain::Position &pos,
                              const Domain::Tile &tile,
                              const Domain::IZoneStore &store,
                              uint32_t otbm_version,
                              size_t &non_v5_zone_tiles,
                              size_t &truncated_zone_tiles) const override;

  bool readSidecar(const std::filesystem::path &map_dir,
                   const std::string &stem, Domain::ChunkedMap &map,
                   Domain::IZoneStore &store,
                   std::vector<std::string> &warnings) const override;

  bool wantsSidecarWrite(const Domain::ChunkedMap &map,
                         const Domain::IZoneStore &store) const override;
  std::string defaultSidecarFilename(const std::string &stem) const override;
  bool writeSidecar(
      const std::filesystem::path &target_path, const Domain::ChunkedMap &map,
      const Domain::IZoneStore &store, std::string &error_out,
      const std::function<bool()> &is_cancelled = nullptr) const override;

  static void synthesizeOrphanZones(Domain::CanaryZoneStore &store,
                                    std::vector<std::string> &warnings);
};

} // namespace MapEditor::IO
