#include "TfsZoneCodec.h"
#include "Domain/FormatRules.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmFastOpaqueParser.h"
#include "IO/Otbm/OtbmReader.h"
#include <cstring>

namespace MapEditor::IO {

std::string_view TfsZoneCodec::systemId() const noexcept {
  return Domain::ZoneSystems::kTfs;
}

std::string_view TfsZoneCodec::displayName() const noexcept {
  return "TFS (OTBM flag 0x0040 IDs)";
}

std::unique_ptr<Domain::IZoneStore> TfsZoneCodec::createEmptyStore() const {
  return std::make_unique<Domain::TfsZoneStore>();
}

bool TfsZoneCodec::isAllowedBy(
    const Domain::EffectiveFormatRules &rules) const noexcept {
  return rules.allow_tfs_zone_flag_0x0040;
}

bool TfsZoneCodec::isHeaderExtAllowedBy(
    const Domain::EffectiveFormatRules & /*rules*/) const noexcept {
  return true;
}

bool TfsZoneCodec::allowsDiskAutoProbe() const noexcept { return false; }

bool TfsZoneCodec::allowsTileFlagBy(
    const Domain::EffectiveFormatRules &rules) const noexcept {
  return rules.allow_tfs_zone_flag_0x0040;
}

ProbeConfidence TfsZoneCodec::probe(const ZoneProbeContext &ctx,
                                    std::string * /*out_sidecar_rel*/) const {
  return ctx.saw_tfs_tile_zones ? ProbeConfidence::ExplicitInOtbm
                                : ProbeConfidence::None;
}

uint32_t TfsZoneCodec::handledTileFlagMask() const noexcept {
  return static_cast<uint32_t>(OtbmTileFlag::ZoneBrush);
}

bool TfsZoneCodec::readOtbmTileFlagTrailingBytes(
    uint32_t tile_flags, std::span<const uint8_t> payload, size_t &offset,
    const Domain::Position &pos, std::vector<uint16_t> &out_zone_ids,
    std::vector<std::string> &warnings) const {
  if ((tile_flags & handledTileFlagMask()) == 0u) {
    return true;
  }
  uint16_t zone_id = 0;
  do {
    if (sizeof(uint16_t) > payload.size() - offset) {
      offset = payload.size();
      OtbmFastDetail::appendOtbmWarning(
          warnings,
          "Truncated TFS zone ID list at " + OtbmFastDetail::formatTilePos(pos));
      return false;
    }
    std::memcpy(&zone_id, payload.data() + offset, sizeof(uint16_t));
    offset += sizeof(uint16_t);
    if (zone_id != 0u) {
      out_zone_ids.push_back(zone_id);
    }
  } while (zone_id != 0u);
  return true;
}

void TfsZoneCodec::applyTileFlagZoneIds(const Domain::Position &pos,
                                        std::span<const uint16_t> zone_ids,
                                        Domain::IZoneStore &store) const {
  if (store.systemId() != Domain::ZoneSystems::kTfs) {
    return;
  }
  auto &tfs = static_cast<Domain::TfsZoneStore &>(store);
  for (uint16_t zid : zone_ids) {
    tfs.addZoneId(pos, zid);
  }
}

uint32_t
TfsZoneCodec::tileFlagMaskFor(const Domain::Position &pos,
                              const Domain::IZoneStore &store) const noexcept {
  if (store.systemId() != Domain::ZoneSystems::kTfs) {
    return 0;
  }
  const auto &tfs = static_cast<const Domain::TfsZoneStore &>(store);
  return tfs.getZoneIds(pos).empty()
             ? 0u
             : static_cast<uint32_t>(OtbmTileFlag::ZoneBrush);
}

void TfsZoneCodec::writeOtbmTileFlagTrailingBytes(
    NodeFileWriteHandle &writer, const Domain::Position &pos,
    const Domain::IZoneStore &store) const {
  if (store.systemId() != Domain::ZoneSystems::kTfs) {
    return;
  }
  const auto &tfs = static_cast<const Domain::TfsZoneStore &>(store);
  const auto &ids = tfs.getZoneIds(pos);
  if (ids.empty()) {
    return;
  }
  for (uint16_t zid : ids) {
    if (zid != 0) {
      writer.writeU16(zid);
    }
  }
  writer.writeU16(0);
}

} // namespace MapEditor::IO
