#pragma once

#include "IZoneCodec.h"

namespace MapEditor::IO {

// OTAcademy/RME TFS zones wire format:
// - No OTBM header attribute, no XML sidecar file.
// - Stored inside OTBM_ATTR_TILE_FLAGS (bit 0x0040) followed immediately by
//   zero or more non-zero uint16_t zone IDs and a terminating uint16_t(0).
class TfsZoneCodec final : public IZoneCodec {
public:
  [[nodiscard]] std::string_view systemId() const noexcept override;
  [[nodiscard]] std::string_view displayName() const noexcept override;
  [[nodiscard]] int priority() const noexcept override { return 90; }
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

  [[nodiscard]] uint32_t handledTileFlagMask() const noexcept override;

  bool readOtbmTileFlagTrailingBytes(
      uint32_t tile_flags, std::span<const uint8_t> payload, size_t &offset,
      const Domain::Position &pos, std::vector<uint16_t> &out_zone_ids,
      std::vector<std::string> &warnings) const override;

  void applyTileFlagZoneIds(const Domain::Position &pos,
                            std::span<const uint16_t> zone_ids,
                            Domain::IZoneStore &store) const override;

  [[nodiscard]] uint32_t
  tileFlagMaskFor(const Domain::Position &pos,
                  const Domain::IZoneStore &store) const noexcept override;

  void writeOtbmTileFlagTrailingBytes(
      NodeFileWriteHandle &writer, const Domain::Position &pos,
      const Domain::IZoneStore &store) const override;
};

} // namespace MapEditor::IO
