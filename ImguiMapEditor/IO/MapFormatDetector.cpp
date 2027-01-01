#include "MapFormatDetector.h"
#include "Domain/FormatRules.h"
#include "IO/SidecarPathUtils.h"
#include "IO/XmlUtils.h"
#include "Utils/PathUtf8.h"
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
  return XmlUtils::peekRootElement(path).root_name_lower;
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
    if (isRegularFile(dir / Utils::toUtf8Path(stem + suffix))) {
      return true;
    }
  }
  return false;
}

} // namespace

Domain::MapFormatProfile FormatDetectionResult::toProfile() const {
  Domain::MapFormatProfile profile;
  profile.server_family = server_family;
  profile.source = source;
  profile.container_format = Domain::MapContainerFormat::Otbm;
  profile.otbm_version = otbm_version;
  profile.compress_gzip = compress_gzip;
  profile.spawn_mode = spawn_mode;
  profile.spawn_codec_id = spawn_codec_id;
  profile.zone_system_id = zone_system_id;
  profile.fluid_mapping = fluid_mapping;
  return profile;
}

Domain::SpawnStorageMode
MapFormatDetector::detectSpawnMode(const SpawnProbeInput &input) {
  // Only trust a safe non-empty ExtSpawnNpcFile path (never an ignored unsafe path).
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
      input.stem.empty() ? Utils::fromUtf8Path(input.otbm_path.stem()) : input.stem;
  const bool is_v5 =
      input.otbm_version >= Domain::toRawOtbmVersion(Domain::OtbmVersion::V5);

  std::string header_spawn_xml_root;
  const bool has_safe_spawn = !input.header_spawn_file.empty() &&
                              isSafeSidecarPath(input.header_spawn_file);
  if (has_safe_spawn) {
    const auto resolved_spawn =
        resolveSidecarFilePath(dir, input.header_spawn_file);
    if (resolved_spawn.exists) {
      header_spawn_xml_root = readXmlRootName(resolved_spawn.path);
    }
    if (header_spawn_xml_root.empty() && !root_lower.empty()) {
      header_spawn_xml_root = root_lower;
    }
    if (header_spawn_xml_root == "monsters" ||
        header_spawn_xml_root == "npcs") {
      return Domain::SpawnStorageMode::SplitMonsterNpc;
    }
    if (header_spawn_xml_root.empty() &&
        (is_v5 ||
         (input.server_family_hint.has_value() &&
          Domain::isProtobufServerFamily(*input.server_family_hint))) &&
        isSplitSpawnFilename(input.header_spawn_file)) {
      return Domain::SpawnStorageMode::SplitMonsterNpc;
    }
  }

  // Non-V5 map with safe ExtSpawnFile pointing to <spawns> and no safe
  // ExtSpawnNpcFile locks Unified and forbids disk probing for stray -npc.xml.
  const bool family_forbids_disk =
      input.server_family_hint.has_value() &&
      !Domain::isProtobufServerFamily(*input.server_family_hint);
  const bool locked_tfs_unified =
      !is_v5 && has_safe_spawn && header_spawn_xml_root == "spawns";
  const bool can_probe_split_disk =
      input.allow_split_disk_probe && !family_forbids_disk &&
      !locked_tfs_unified &&
      (is_v5 ||
       (input.server_family_hint.has_value() &&
        Domain::isProtobufServerFamily(*input.server_family_hint)));

  if (can_probe_split_disk && hasCanarySplitSidecarOnDisk(dir, stem)) {
    return Domain::SpawnStorageMode::SplitMonsterNpc;
  }

  if (header_spawn_xml_root == "spawns" || root_lower == "spawns") {
    return Domain::SpawnStorageMode::Unified;
  }

  if (!stem.empty() && !dir.empty()) {
    if (isRegularFile(dir / Utils::toUtf8Path(stem + "-spawn.xml")) ||
        isRegularFile(dir / Utils::toUtf8Path(stem + "-spawns.xml"))) {
      return Domain::SpawnStorageMode::Unified;
    }
  }

  const bool is_protobuf_hint =
      input.server_family_hint.has_value() &&
      Domain::isProtobufServerFamily(*input.server_family_hint);
  return (is_v5 || is_protobuf_hint)
             ? Domain::SpawnStorageMode::SplitMonsterNpc
             : Domain::SpawnStorageMode::Unified;
}

Domain::ZoneSystemId MapFormatDetector::detectZoneSystem(
    const ZoneCodecRegistry &registry, const ZoneProbeContext &ctx,
    std::vector<std::string> &warnings, std::string *out_sidecar_rel,
    bool allow_disk_probe, const Domain::EffectiveFormatRules *rules) {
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
    if (conf == ProbeConfidence::SidecarAutoDetected) {
      if (!codec_ptr->allowsDiskAutoProbe()) {
        continue;
      }
      if (rules != nullptr) {
        if (!codec_ptr->isAllowedBy(*rules)) {
          continue;
        }
      } else if (!allow_disk_probe) {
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
  const bool is_gzip = hdr.is_compressed || hdr.version.is_compressed;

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

  const auto dir = input.otbm_path.parent_path();
  const std::string stem = Utils::fromUtf8Path(input.otbm_path.stem());
  const auto resolved_spawn =
      has_safe_spawn ? resolveSidecarFilePath(dir, header_spawn)
                     : ResolvedSidecarFilePath{};
  std::string spawn_xml_root = Utils::toLowerAscii(input.detected_xml_root);
  if (spawn_xml_root.empty() && resolved_spawn.exists) {
    spawn_xml_root = readXmlRootName(resolved_spawn.path);
  }
  const bool spawn_is_explicit_split =
      has_safe_npc ||
      (has_safe_spawn &&
       (spawn_xml_root == "monsters" || spawn_xml_root == "npcs"));

  const Domain::OtbmHeaderFacts facts{
      .otbm_version = Domain::otbmVersionFromRaw(raw_ver),
      .items_major = hdr.version.client_version_major,
      .items_minor = hdr.version.client_version_minor,
      .has_parsed_header =
          hdr.success || hdr.version.width > 0 || hdr.version.height > 0,
      .is_compressed = is_gzip,
      .is_sec = false,
      .saw_canary_tile_zones = hdr.saw_canary_tile_zones,
      .saw_tfs_tile_zones = hdr.saw_tfs_tile_zones,
      .has_ext_spawn_npc_file = has_safe_npc,
      .has_ext_zone_file = has_safe_zone,
      .has_explicit_split_spawn = spawn_is_explicit_split,
      .has_explicit_unified_spawn =
          has_safe_spawn && !has_safe_npc && spawn_xml_root == "spawns",
      .client_data_source = input.client_data_source,
  };
  Domain::MapFormatProfile inferred =
      Domain::inferHeaderFormatProfile(facts);

  // Tier 3 (no client loaded and no hard header signals): check canonical
  // Canary sidecars on disk (-monster.xml / -npc.xml / -zones.xml) only when
  // no unified -spawn.xml is present.
  if (!input.client_data_source.has_value() &&
      inferred.source != Domain::FormatDetectionSource::DetectedFromFile &&
      !stem.empty() && !dir.empty()) {
    const bool has_unified_disk =
        isRegularFile(dir / Utils::toUtf8Path(stem + "-spawn.xml")) ||
        isRegularFile(dir / Utils::toUtf8Path(stem + "-spawns.xml"));
    const bool has_canary_disk =
        hasCanarySplitSidecarOnDisk(dir, stem) ||
        isRegularFile(dir / Utils::toUtf8Path(stem + "-zones.xml"));
    if (!has_unified_disk && has_canary_disk) {
      inferred.server_family = Domain::ServerFamily::Canary;
      inferred.source = Domain::FormatDetectionSource::DetectedFromFile;
      inferred.fluid_mapping = Domain::FluidMapping::Canary;
      inferred.spawn_mode = Domain::SpawnStorageMode::SplitMonsterNpc;
      inferred.spawn_codec_id = std::string(Domain::SpawnCodecs::kCanarySplit);
    }
  }

  out.server_family = inferred.server_family;
  out.source = inferred.source;
  out.otbm_version = inferred.otbm_version;
  out.compress_gzip = inferred.compress_gzip;
  out.disk_probing_forbidden =
      !Domain::isProtobufServerFamily(out.server_family);
  out.fluid_mapping = input.detected_fluid_mapping.value_or(
      Domain::defaultFluidForFamily(out.server_family));

  const bool allow_canary_disk = !out.disk_probing_forbidden;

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

  const Domain::EffectiveFormatRules inferred_rules =
      Domain::resolveFormatRules(inferred, nullptr, facts.items_major,
                                 facts.items_minor);
  ZoneProbeContext zctx;
  zctx.otbm_path = input.otbm_path;
  zctx.stem = stem;
  zctx.otbm_version = raw_ver;
  zctx.header_zone_file = has_safe_zone ? header_zone : std::string{};
  zctx.saw_canary_tile_zones = hdr.saw_canary_tile_zones;
  zctx.saw_tfs_tile_zones = hdr.saw_tfs_tile_zones;
  zctx.seen_custom_zone_systems = hdr.seen_custom_zone_systems;
  zctx.warnings = &out.warnings;
  out.zone_system_id = detectZoneSystem(
      registry, zctx, out.warnings, &out.detected_zone_sidecar_rel,
      allow_canary_disk, &inferred_rules);

  return out;
}

bool MapFormatDetector::isHeaderProtobufMap(
    const std::filesystem::path &otbm_path, const OtbmResult &header) {
  if (!header.success) {
    return false;
  }
  FormatDetectionInput input;
  input.otbm_path = otbm_path;
  input.header = header;
  const auto codecs = ZoneCodecRegistry::createDefault();
  const FormatDetectionResult detected = detect(input, codecs);
  return Domain::isProtobufServerFamily(detected.server_family);
}

bool MapFormatDetector::isProtobufCompatibleOtbmHeader(
    uint32_t raw_otbm_version, uint32_t items_major, uint32_t items_minor,
    const Domain::MapFormatProfile *profile) noexcept {
  if (profile && Domain::isProtobufServerFamily(profile->server_family)) {
    return true;
  }
  const uint32_t v3 = Domain::toRawOtbmVersion(Domain::OtbmVersion::V3);
  const uint32_t v4 = Domain::toRawOtbmVersion(Domain::OtbmVersion::V4);
  const uint32_t v5 = Domain::toRawOtbmVersion(Domain::OtbmVersion::V5);
  if (raw_otbm_version == v3 && items_major == 3u && items_minor == 62u) {
    return true;
  }
  if (raw_otbm_version == v4 && items_major == 4u && items_minor == 4u) {
    return true;
  }
  return raw_otbm_version >= v5 &&
         ((items_major == 0u && items_minor == 0u) ||
          (items_major == 4u && items_minor == 4u));
}

} // namespace MapEditor::IO
