#include "MapFormatDetector.h"
#include "Domain/FormatRules.h"
#include "IO/SidecarPathUtils.h"
#include "Utils/AsciiStringUtils.h"
#include <format>
#include <pugixml.hpp>
#include <system_error>

namespace MapEditor::IO {
namespace {

bool isRegularFile(const std::filesystem::path &p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::is_regular_file(p, ec);
}

std::string readXmlRootName(const std::filesystem::path &path) {
  if (!isRegularFile(path)) {
    return {};
  }
  pugi::xml_document doc;
  if (!doc.load_file(path.c_str())) {
    return {};
  }
  for (pugi::xml_node n = doc.first_child(); n; n = n.next_sibling()) {
    if (n.type() == pugi::node_element) {
      return Utils::toLowerAscii(n.name());
    }
  }
  return {};
}

[[nodiscard]] bool isSplitSpawnFilename(std::string_view name) noexcept {
  return Utils::endsWithInsensitive(name, "-monster.xml") ||
         Utils::endsWithInsensitive(name, "-monsters.xml") ||
         Utils::endsWithInsensitive(name, "-npc.xml") ||
         Utils::endsWithInsensitive(name, "-npcs.xml") ||
         Utils::endsWithInsensitive(name, "-spawn-npc.xml");
}

[[nodiscard]] bool hasCanarySplitSidecarOnDisk(const std::filesystem::path &dir,
                                               const std::string &stem) {
  if (stem.empty() || dir.empty()) {
    return false;
  }
  for (const char *suffix : {"-npc.xml", "-npcs.xml", "-spawn-npc.xml",
                             "-monster.xml", "-monsters.xml"}) {
    if (isRegularFile(dir / toUtf8Path(stem + suffix))) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] Domain::FluidMapping
defaultFluidForFamily(Domain::ServerFamily family) noexcept {
  switch (family) {
  case Domain::ServerFamily::Canary:
    return Domain::FluidMapping::Canary;
  case Domain::ServerFamily::Srv:
    return Domain::FluidMapping::Srv;
  case Domain::ServerFamily::Tfs:
    return Domain::FluidMapping::Tfs;
  }
  return Domain::FluidMapping::Tfs;
}

} // namespace

Domain::MapFormatProfile FormatDetectionResult::toProfile() const {
  Domain::MapFormatProfile profile;
  profile.server_family = server_family;
  profile.source = source;
  profile.container_format = Domain::MapContainerFormat::Otbm;
  profile.otbm_version = otbm_version;
  profile.compress_gzip = compress_gzip;
  profile.use_attribute_map = use_attribute_map;
  profile.spawn_mode = spawn_mode;
  profile.spawn_codec_id = spawn_codec_id;
  profile.zone_system_id = zone_system_id;
  profile.fluid_mapping = fluid_mapping;
  return profile;
}

Domain::SpawnStorageMode
MapFormatDetector::detectSpawnMode(const SpawnProbeInput &input) {
  // P0-08: Only trust a safe non-empty ExtSpawnNpcFile path (never an ignored unsafe path).
  const bool has_safe_npc =
      !input.header_npc_file.empty() && isSafeSidecarPath(input.header_npc_file);
  if (has_safe_npc) {
    return Domain::SpawnStorageMode::SplitMonsterNpc;
  }

  const std::string root_lower = Utils::toLowerAscii(input.detected_xml_root);
  if (root_lower == "monsters" || root_lower == "npcs") {
    return Domain::SpawnStorageMode::SplitMonsterNpc;
  }

  const auto dir = input.otbm_path.parent_path();
  const std::string stem =
      input.stem.empty() ? fromUtf8Path(input.otbm_path.stem()) : input.stem;
  const bool is_v5_or_v6 =
      input.otbm_version >= Domain::toRawOtbmVersion(Domain::OtbmVersion::V5);

  std::string header_spawn_xml_root;
  const bool has_safe_spawn = !input.header_spawn_file.empty() &&
                              isSafeSidecarPath(input.header_spawn_file);
  if (has_safe_spawn) {
    if (isSplitSpawnFilename(input.header_spawn_file)) {
      return Domain::SpawnStorageMode::SplitMonsterNpc;
    }
    header_spawn_xml_root =
        readXmlRootName(dir / toUtf8Path(input.header_spawn_file));
    if (header_spawn_xml_root.empty() && !root_lower.empty()) {
      header_spawn_xml_root = root_lower;
    }
    if (header_spawn_xml_root == "monsters" ||
        header_spawn_xml_root == "npcs") {
      return Domain::SpawnStorageMode::SplitMonsterNpc;
    }
  }

  // Tier 1 lock (P0-08): Non-V5/V6 map with safe ExtSpawnFile pointing to <spawns>
  // and no safe ExtSpawnNpcFile locks Unified and FORBIDS disk probing for stray -npc.xml.
  const bool family_forbids_disk =
      input.server_family_hint.has_value() &&
      *input.server_family_hint != Domain::ServerFamily::Canary;
  const bool locked_tfs_unified =
      !is_v5_or_v6 && has_safe_spawn && header_spawn_xml_root == "spawns";
  const bool can_probe_split_disk =
      input.allow_split_disk_probe && !family_forbids_disk &&
      !locked_tfs_unified &&
      (is_v5_or_v6 ||
       (input.server_family_hint.has_value() &&
        *input.server_family_hint == Domain::ServerFamily::Canary));

  if (can_probe_split_disk && hasCanarySplitSidecarOnDisk(dir, stem)) {
    return Domain::SpawnStorageMode::SplitMonsterNpc;
  }

  if (header_spawn_xml_root == "spawns" || root_lower == "spawns") {
    return Domain::SpawnStorageMode::Unified;
  }

  if (!stem.empty() && !dir.empty()) {
    if (isRegularFile(dir / toUtf8Path(stem + "-spawn.xml")) ||
        isRegularFile(dir / toUtf8Path(stem + "-spawns.xml"))) {
      return Domain::SpawnStorageMode::Unified;
    }
  }

  return is_v5_or_v6 ? Domain::SpawnStorageMode::SplitMonsterNpc
                     : Domain::SpawnStorageMode::Unified;
}

Domain::ZoneSystemId MapFormatDetector::detectZoneSystem(
    const ZoneCodecRegistry &registry, const ZoneProbeContext &ctx,
    std::vector<std::string> &warnings, std::string *out_sidecar_rel,
    bool allow_canary_disk_probe) {
  ProbeConfidence best_conf = ProbeConfidence::None;
  const IZoneCodec *best_codec = nullptr;
  std::string best_sidecar;

  for (const auto &codec_ptr : registry.all()) {
    if (!codec_ptr) {
      continue;
    }
    std::string rel;
    const ProbeConfidence conf = codec_ptr->probe(ctx, &rel);
    if (conf == ProbeConfidence::None) {
      continue;
    }
    if (conf == ProbeConfidence::SidecarAutoDetected &&
        codec_ptr->systemId() == Domain::ZoneSystems::kCanary) {
      if (!allow_canary_disk_probe) {
        continue;
      }
      // Tier 3 (P1-12): Only canonical *-zones.xml (never singular *-zone.xml).
      if (!rel.empty() && !Utils::endsWithInsensitive(rel, "-zones.xml")) {
        continue;
      }
    }

    if (!best_codec || conf > best_conf) {
      best_conf = conf;
      best_codec = codec_ptr.get();
      best_sidecar = std::move(rel);
    } else if (conf == best_conf) {
      const std::string_view chosen =
          codec_ptr->priority() > best_codec->priority()
              ? codec_ptr->systemId()
              : best_codec->systemId();
      warnings.push_back(std::format(
          "Zone format conflict between '{}' and '{}' (same confidence); selecting '{}'",
          best_codec->systemId(), codec_ptr->systemId(), chosen));
      if (codec_ptr->priority() > best_codec->priority()) {
        best_codec = codec_ptr.get();
        best_sidecar = std::move(rel);
      }
    }
  }

  if (!best_codec) {
    return {};
  }
  if (out_sidecar_rel) {
    *out_sidecar_rel = std::move(best_sidecar);
  }
  return std::string(best_codec->systemId());
}

FormatDetectionResult
MapFormatDetector::detect(const FormatDetectionInput &input,
                          const ZoneCodecRegistry &registry) {
  FormatDetectionResult out;
  const auto &hdr = input.header;
  const uint32_t raw_ver =
      std::max(hdr.version.raw_version, hdr.version.otbm_version);
  out.otbm_version = Domain::otbmVersionFromRaw(raw_ver);

  const bool is_gzip = hdr.is_compressed || hdr.version.is_compressed;
  const bool is_v6 = (out.otbm_version == Domain::OtbmVersion::V6);
  const bool is_v5 = (out.otbm_version == Domain::OtbmVersion::V5);
  out.compress_gzip = is_gzip;

  const std::string header_spawn =
      !hdr.spawn_file.empty() ? hdr.spawn_file : hdr.version.spawn_file;
  const std::string header_monster =
      !hdr.monster_file.empty() ? hdr.monster_file : hdr.version.monster_file;
  const std::string header_npc =
      !hdr.npc_file.empty() ? hdr.npc_file : hdr.version.npc_file;
  const std::string header_zone =
      !hdr.zone_file.empty() ? hdr.zone_file : hdr.version.zone_file;

  const bool has_safe_spawn =
      !header_spawn.empty() && isSafeSidecarPath(header_spawn);
  const bool has_safe_npc =
      !header_npc.empty() && isSafeSidecarPath(header_npc);
  const bool has_safe_zone =
      !header_zone.empty() && isSafeSidecarPath(header_zone);

  const bool header_has_dims =
      hdr.success || hdr.version.width > 0 || hdr.version.height > 0;
  const bool items_4_4 = (hdr.version.client_version_major == 4u &&
                          hdr.version.client_version_minor == 4u);
  const bool items_0_0 = header_has_dims &&
                         hdr.version.client_version_major == 0u &&
                         hdr.version.client_version_minor == 0u;

  const auto dir = input.otbm_path.parent_path();
  const std::string stem = fromUtf8Path(input.otbm_path.stem());
  std::string spawn_xml_root = Utils::toLowerAscii(input.detected_xml_root);
  if (spawn_xml_root.empty() && has_safe_spawn) {
    spawn_xml_root = readXmlRootName(dir / toUtf8Path(header_spawn));
  }
  const bool spawn_is_explicit_split =
      has_safe_npc ||
      (has_safe_spawn &&
       (isSplitSpawnFilename(header_spawn) || spawn_xml_root == "monsters" ||
        spawn_xml_root == "npcs"));

  // ===== Tier 1: OTBM Binary Evidence =====
  const bool tier1_canary_wire =
      is_gzip || is_v6 || input.saw_attribute_map_128 ||
      hdr.saw_canary_tile_zones || has_safe_npc || has_safe_zone || is_v5 ||
      items_4_4 || items_0_0 || spawn_is_explicit_split;

  bool family_determined = false;
  if (tier1_canary_wire) {
    out.server_family = Domain::ServerFamily::Canary;
    out.source = Domain::FormatDetectionSource::DetectedFromFile;
    family_determined = true;
    if (is_v6 || input.saw_attribute_map_128) {
      out.use_attribute_map = true;
    } else if (is_gzip) {
      out.use_attribute_map = input.saw_attribute_map_128;
    } else if (input.has_attribute_map_scan) {
      out.use_attribute_map = input.saw_attribute_map_128;
    } else {
      out.use_attribute_map = true;
    }
  } else if (hdr.saw_tfs_tile_zones) {
    out.server_family = Domain::ServerFamily::Tfs;
    out.source = Domain::FormatDetectionSource::DetectedFromFile;
    out.disk_probing_forbidden = true;
    family_determined = true;
  } else if (has_safe_spawn && !has_safe_npc && spawn_xml_root == "spawns") {
    // Safe ExtSpawnFile with root <spawns> and no ExtSpawnNpcFile locks TFS + Unified
    // and FORBIDS disk probing for stray Canary -npc.xml / -zones.xml (P0-08).
    out.server_family = Domain::ServerFamily::Tfs;
    out.source = Domain::FormatDetectionSource::DetectedFromFile;
    out.disk_probing_forbidden = true;
    family_determined = true;
  }

  // ===== Tier 2: Client ItemDataSource + Detected FluidMapping =====
  if (!family_determined) {
    if (input.client_data_source.has_value()) {
      out.server_family = Domain::inferServerFamily(*input.client_data_source);
      out.source = Domain::FormatDetectionSource::InferredFromClient;
      if (*input.client_data_source == Domain::ItemDataSource::Protobuf) {
        out.use_attribute_map = input.has_attribute_map_scan
                                    ? input.saw_attribute_map_128
                                    : !is_gzip;
      } else {
        // OTB / SRV / DAT with zero Tier 1 Canary evidence: forbid Canary disk probing.
        out.disk_probing_forbidden = true;
      }
    } else {
      out.server_family = Domain::ServerFamily::Tfs;
      out.source = Domain::FormatDetectionSource::InferredFromClient;
      out.disk_probing_forbidden = true;
    }
  }

  out.fluid_mapping = input.detected_fluid_mapping.value_or(
      defaultFluidForFamily(out.server_family));

  // ===== Tier 3: Spawns & Zones (Canary disk probing only for Canary family) =====
  const bool allow_canary_disk =
      (out.server_family == Domain::ServerFamily::Canary) &&
      !out.disk_probing_forbidden;

  SpawnProbeInput spawn_in;
  spawn_in.otbm_path = input.otbm_path;
  spawn_in.stem = stem;
  spawn_in.otbm_version = raw_ver;
  spawn_in.header_spawn_file = has_safe_spawn ? header_spawn : std::string{};
  spawn_in.header_monster_file =
      isSafeSidecarPath(header_monster) ? header_monster : std::string{};
  spawn_in.header_npc_file = has_safe_npc ? header_npc : std::string{};
  spawn_in.has_ext_spawn_npc_file = has_safe_npc;
  spawn_in.detected_xml_root = spawn_xml_root;
  spawn_in.server_family_hint = out.server_family;
  spawn_in.allow_split_disk_probe = allow_canary_disk;
  out.spawn_mode = detectSpawnMode(spawn_in);
  out.spawn_codec_id = std::string(
      out.spawn_mode == Domain::SpawnStorageMode::SplitMonsterNpc
          ? Domain::SpawnCodecs::kCanarySplit
          : Domain::SpawnCodecs::kTfsUnified);

  ZoneProbeContext zctx;
  zctx.otbm_path = input.otbm_path;
  zctx.stem = stem;
  zctx.otbm_version = raw_ver;
  zctx.header_zone_file = has_safe_zone ? header_zone : std::string{};
  zctx.saw_canary_tile_zones = hdr.saw_canary_tile_zones;
  zctx.saw_tfs_tile_zones = hdr.saw_tfs_tile_zones;
  zctx.seen_custom_zone_systems = hdr.seen_custom_zone_systems;
  zctx.warnings = &out.warnings;
  out.zone_system_id =
      detectZoneSystem(registry, zctx, out.warnings,
                       &out.detected_zone_sidecar_rel, allow_canary_disk);

  return out;
}

Domain::MapFormatProfile MapFormatDetector::probeFileHeaderAndSidecars(
    const std::filesystem::path &otbm_path, const OtbmResult &header,
    const ZoneCodecRegistry &registry, std::vector<std::string> &warnings) {
  FormatDetectionInput input;
  input.otbm_path = otbm_path;
  input.header = header;
  const FormatDetectionResult detected = detect(input, registry);
  warnings.insert(warnings.end(), detected.warnings.begin(),
                  detected.warnings.end());
  return detected.toProfile();
}

} // namespace MapEditor::IO
