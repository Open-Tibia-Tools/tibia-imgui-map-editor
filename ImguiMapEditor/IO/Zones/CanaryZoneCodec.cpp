#include "CanaryZoneCodec.h"
#include "IO/XmlUtils.h"
#include "Domain/ChunkedMap.h"
#include "Domain/FormatRules.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/SidecarPathUtils.h"
#include "IO/ZonesXmlReader.h"
#include "IO/ZonesXmlWriter.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <cstring>
#include <format>
#include <pugixml.hpp>
#include <spdlog/spdlog.h>
#include <system_error>

namespace MapEditor::IO {

namespace {

bool isZoneSidecarFile(const std::filesystem::path &p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::is_regular_file(p, ec) && !ec;
}

bool looksLikeCanaryZonesXml(const std::filesystem::path &p) {
  return isZoneSidecarFile(p) &&
         XmlUtils::peekRootElement(p).root_name_lower == "zones";
}

} // namespace

std::string_view CanaryZoneCodec::systemId() const noexcept {
  return Domain::ZoneSystems::kCanary;
}

std::string_view CanaryZoneCodec::displayName() const noexcept {
  return "Canary (zones.xml + TileZone)";
}

std::unique_ptr<Domain::IZoneStore> CanaryZoneCodec::createEmptyStore() const {
  return std::make_unique<Domain::CanaryZoneStore>();
}

bool CanaryZoneCodec::isAllowedBy(
    const Domain::EffectiveFormatRules &rules) const noexcept {
  return rules.allow_canary_tile_zone_19;
}

bool CanaryZoneCodec::isHeaderExtAllowedBy(
    const Domain::EffectiveFormatRules &rules) const noexcept {
  return rules.allow_ext_zone_file_24;
}

bool CanaryZoneCodec::allowsDiskAutoProbe() const noexcept { return true; }

bool CanaryZoneCodec::allowsTileFlagBy(
    const Domain::EffectiveFormatRules & /*rules*/) const noexcept {
  return false;
}

ProbeConfidence CanaryZoneCodec::probe(const ZoneProbeContext &ctx,
                                       std::string *out_sidecar_rel) const {
  if (ctx.saw_canary_tile_zones) {
    return ProbeConfidence::ExplicitInOtbm;
  }

  const auto dir = ctx.otbm_path.parent_path();
  if (!ctx.header_zone_file.empty() && isSafeSidecarPath(ctx.header_zone_file)) {
    const auto resolved_zone = resolveSidecarFilePath(dir, ctx.header_zone_file);
    // An explicit ExtZoneFile header declares Canary intent even if the sidecar
    // XML is temporarily absent; avoid parsing the XML during format probing.
    if (out_sidecar_rel) {
      *out_sidecar_rel = resolved_zone.utf8_relative;
    }
    return ProbeConfidence::DeclaredInHeader;
  }

  if (!ctx.stem.empty() && !dir.empty()) {
    const std::string candidate = ctx.stem + "-zones.xml";
    if (isSafeSidecarPath(candidate) &&
        looksLikeCanaryZonesXml(dir / Utils::toUtf8Path(candidate))) {
      if (out_sidecar_rel) {
        *out_sidecar_rel = candidate;
      }
      return ProbeConfidence::SidecarAutoDetected;
    }
  }
  return ProbeConfidence::None;
}

bool CanaryZoneCodec::handlesOtbmTileNode(uint8_t node_type) const noexcept {
  return node_type == static_cast<uint8_t>(OtbmNode::TileZone);
}

bool CanaryZoneCodec::readOtbmTileExtension(uint8_t node_type,
                                            std::span<const uint8_t> payload,
                                            const Domain::Position &pos,
                                            Domain::IZoneStore &store,
                                            std::vector<std::string> &warnings,
                                            std::string &error) const {
  if (node_type != static_cast<uint8_t>(OtbmNode::TileZone) ||
      store.systemId() != Domain::ZoneSystems::kCanary) {
    return false;
  }
  if (payload.size() < sizeof(uint16_t)) {
    error = "Truncated OTBM_TILE_ZONE payload";
    return false;
  }
  uint16_t zcount = 0;
  std::memcpy(&zcount, payload.data(), sizeof(uint16_t));
  if (payload.size() !=
      sizeof(uint16_t) + static_cast<size_t>(zcount) * sizeof(uint16_t)) {
    return false;
  }

  auto &canary = static_cast<Domain::CanaryZoneStore &>(store);
  for (uint16_t i = 0; i < zcount; ++i) {
    uint16_t zid = 0;
    std::memcpy(&zid,
                payload.data() + sizeof(uint16_t) +
                    static_cast<size_t>(i) * sizeof(uint16_t),
                sizeof(uint16_t));
    if (zid == 0) {
      warnings.push_back(std::format("Rejected zone ID 0 at ({},{},{})", pos.x,
                                     pos.y, pos.z));
    } else {
      canary.addZoneId(pos, zid);
    }
  }
  return true;
}

bool CanaryZoneCodec::writeOtbmHeaderAttrs(
    NodeFileWriteHandle &writer, const Domain::ChunkedMap &map,
    const std::filesystem::path &otbm_path,
    std::vector<std::string> &warnings,
    std::optional<std::string_view> sidecar_override) const {
  std::string zone_file;
  if (sidecar_override.has_value()) {
    zone_file.assign(*sidecar_override);
  } else {
    zone_file = map.getZoneFile();
    if (zone_file.empty()) {
      const auto *canary = map.getCanaryZoneStore();
      const bool explicit_canary =
          map.getFormatProfile().zone_system_id == Domain::ZoneSystems::kCanary;
      if ((canary && !canary->empty()) || explicit_canary) {
        zone_file = Utils::fromUtf8Path(otbm_path.stem()) + "-zones.xml";
      }
    }
  }
  if (zone_file.empty()) {
    return false;
  }
  const std::string utf8_zone_file = Utils::normalizeLegacyBytesToUtf8(zone_file);
  const std::string safe_rel = serializeSafeRelativeSidecar(utf8_zone_file);
  if (safe_rel.empty()) {
    warnings.push_back("Omitted unsafe zone file path '" + utf8_zone_file + "'");
    return false;
  }
  if (safe_rel.size() > 0xFFFFu) {
    warnings.push_back("Omitted oversized zone file path (> 65535 bytes)");
    return false;
  }
  writer.writeU8(static_cast<uint8_t>(OtbmAttribute::ExtZoneFile));
  writer.writeString(safe_rel);
  return true;
}

void CanaryZoneCodec::writeOtbmTileExtension(
    NodeFileWriteHandle &writer, const Domain::Position &pos,
    const Domain::Tile & /*tile*/, const Domain::IZoneStore &store,
    uint32_t otbm_version, size_t &non_v5_zone_tiles,
    size_t &truncated_zone_tiles) const {
  if (store.systemId() != Domain::ZoneSystems::kCanary) {
    return;
  }
  const auto &canary = static_cast<const Domain::CanaryZoneStore &>(store);
  const auto &zone_ids = canary.getZoneIds(pos);
  if (zone_ids.empty()) {
    return;
  }

  std::vector<uint16_t> valid_zones;
  valid_zones.reserve(zone_ids.size());
  for (uint16_t zid : zone_ids) {
    if (zid != 0) {
      valid_zones.push_back(zid);
    }
  }
  if (valid_zones.empty()) {
    return;
  }
  // Canary/Crystal support OTBM_TILE_ZONE on V2..V5; only V1 is unsupported.
  if (otbm_version == static_cast<uint32_t>(OtbmVersion::V1)) {
    non_v5_zone_tiles++;
  }
  if (valid_zones.size() > 0xFFFFu) {
    truncated_zone_tiles++;
    valid_zones.resize(0xFFFFu);
  }
  writer.startNode(static_cast<uint8_t>(OtbmNode::TileZone));
  writer.writeU16(static_cast<uint16_t>(valid_zones.size()));
  for (uint16_t zid : valid_zones) {
    writer.writeU16(zid);
  }
  writer.endNode();
}

bool CanaryZoneCodec::readSidecar(const std::filesystem::path &map_dir,
                                  const std::string &stem,
                                  Domain::ChunkedMap &map,
                                  Domain::IZoneStore &store,
                                  std::vector<std::string> &warnings) const {
  if (store.systemId() != Domain::ZoneSystems::kCanary) {
    return false;
  }
  auto &canary = static_cast<Domain::CanaryZoneStore &>(store);

  std::filesystem::path resolved;
  bool used_fallback = false;
  std::string rel_name;

  const std::string header_zone = map.getZoneFile();
  const bool header_zone_declared =
      !header_zone.empty() && isSafeSidecarPath(header_zone);
  bool header_zone_missing = false;
  if (header_zone_declared) {
    const auto cand = resolveSidecarFilePath(map_dir, header_zone);
    if (((cand.exists && cand.utf8_relative != header_zone) ||
         !Utils::isValidUtf8(header_zone)) &&
        !cand.utf8_relative.empty()) {
      map.setZoneFile(cand.utf8_relative);
    }
    if (cand.exists) {
      resolved = cand.path;
      rel_name = cand.utf8_relative;
    } else {
      header_zone_missing = true;
    }
  }
  if (resolved.empty()) {
    const std::string fb = stem + "-zones.xml";
    if (isSafeSidecarPath(fb)) {
      const auto cand = map_dir / Utils::toUtf8Path(fb);
      if (isZoneSidecarFile(cand)) {
        resolved = cand;
        rel_name = fb;
        used_fallback = true;
      }
    }
  }
  if (header_zone_missing) {
    const std::string msg =
        used_fallback
            ? std::format(
                  "Configured zone sidecar '{}' was not found; loaded fallback '{}' instead",
                  header_zone, rel_name)
            : std::format("Configured zone sidecar '{}' was not found",
                          header_zone);
    spdlog::warn("{}", msg);
    warnings.push_back(msg);
  }

  if (!resolved.empty()) {
    if (used_fallback && map.getZoneFile().empty()) {
      map.setZoneFile(rel_name);
    }
    const auto res = ZonesXmlReader::read(resolved, map);
    Utils::appendUniqueStrings(warnings, res.warnings);
    if (!res.success) {
      const std::string msg = std::format(
          "Failed to load zones XML '{}': {}", Utils::fromUtf8Path(resolved), res.error);
      spdlog::warn("{}", msg);
      warnings.push_back(msg);
    }
  }

  synthesizeOrphanZones(canary, warnings);
  return true;
}

bool CanaryZoneCodec::wantsSidecarWrite(const Domain::ChunkedMap &map,
                                        const Domain::IZoneStore &store) const {
  return !map.getZoneFile().empty() || !store.empty() ||
         map.getFormatProfile().zone_system_id == Domain::ZoneSystems::kCanary;
}

std::string
CanaryZoneCodec::defaultSidecarFilename(const std::string &stem) const {
  return stem + "-zones.xml";
}

bool CanaryZoneCodec::writeSidecar(
    const std::filesystem::path &target_path, const Domain::ChunkedMap &map,
    const Domain::IZoneStore & /*store*/, std::string &error_out,
    const std::function<bool()> &is_cancelled) const {
  return ZonesXmlWriter::write(target_path, map, &error_out, is_cancelled);
}

void CanaryZoneCodec::synthesizeOrphanZones(Domain::CanaryZoneStore &store,
                                            std::vector<std::string> &warnings) {
  std::vector<uint16_t> missing_ids;
  const auto &defined = store.getZones();
  for (uint16_t zid : store.getUsedZoneIds()) {
    if (zid != 0 && !defined.contains(zid)) {
      missing_ids.push_back(zid);
    }
  }
  if (missing_ids.empty()) {
    return;
  }
  std::sort(missing_ids.begin(), missing_ids.end());
  for (uint16_t zid : missing_ids) {
    const std::string placeholder = std::format("Zone {}", zid);
    store.addZone(zid, placeholder);
    spdlog::warn(
        "Synthesized placeholder zone '{}' (id {}) from tile references",
        placeholder, zid);
  }
  warnings.push_back(std::format(
      "Synthesized {} missing zone definition(s) from tile references",
      missing_ids.size()));
}

} // namespace MapEditor::IO
