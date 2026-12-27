#include "MapFormatDetector.h"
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
  const pugi::xml_node root = doc.first_child();
  for (pugi::xml_node n = root; n; n = n.next_sibling()) {
    if (n.type() == pugi::node_element) {
      return Utils::toLowerAscii(n.name());
    }
  }
  return {};
}

} // namespace

Domain::SpawnStorageMode
MapFormatDetector::detectSpawnMode(const SpawnProbeInput &input) {
  if (input.has_ext_spawn_npc_file || !input.header_npc_file.empty()) {
    return Domain::SpawnStorageMode::SplitMonsterNpc;
  }

  const std::string root_lower = Utils::toLowerAscii(input.detected_xml_root);
  if (root_lower == "monsters" || root_lower == "npcs") {
    return Domain::SpawnStorageMode::SplitMonsterNpc;
  }

  const auto dir = input.otbm_path.parent_path();
  const std::string stem =
      input.stem.empty() ? fromUtf8Path(input.otbm_path.stem()) : input.stem;

  std::string header_spawn_xml_root;
  if (!input.header_spawn_file.empty() &&
      isSafeSidecarPath(input.header_spawn_file)) {
    if (Utils::endsWithInsensitive(input.header_spawn_file, "-monster.xml") ||
        Utils::endsWithInsensitive(input.header_spawn_file, "-monsters.xml") ||
        Utils::endsWithInsensitive(input.header_spawn_file, "-npc.xml") ||
        Utils::endsWithInsensitive(input.header_spawn_file, "-npcs.xml") ||
        Utils::endsWithInsensitive(input.header_spawn_file, "-spawn-npc.xml")) {
      return Domain::SpawnStorageMode::SplitMonsterNpc;
    }
    header_spawn_xml_root =
        readXmlRootName(dir / toUtf8Path(input.header_spawn_file));
    if (header_spawn_xml_root == "monsters" ||
        header_spawn_xml_root == "npcs") {
      return Domain::SpawnStorageMode::SplitMonsterNpc;
    }
  }

  // Probe disk for split NPC/monster sidecars BEFORE returning Unified on
  // <spawns>, so hybrid maps with -spawn.xml + -npc.xml (without header attr 23)
  // never silently drop NPCs while preserving S3 V5+Unified (no -npc.xml on disk).
  if (!stem.empty() && !dir.empty()) {
    for (const auto &suffix : {"-npc.xml", "-npcs.xml", "-spawn-npc.xml",
                               "-monster.xml", "-monsters.xml"}) {
      if (isRegularFile(dir / toUtf8Path(stem + suffix))) {
        return Domain::SpawnStorageMode::SplitMonsterNpc;
      }
    }
  }

  if (header_spawn_xml_root == "spawns") {
    return Domain::SpawnStorageMode::Unified;
  }

  if (!stem.empty() && !dir.empty()) {
    if (isRegularFile(dir / toUtf8Path(stem + "-spawn.xml")) ||
        isRegularFile(dir / toUtf8Path(stem + "-spawns.xml"))) {
      return Domain::SpawnStorageMode::Unified;
    }
  }

  if (root_lower == "spawns") {
    return Domain::SpawnStorageMode::Unified;
  }

  return (input.otbm_version == static_cast<uint32_t>(OtbmVersion::V5))
             ? Domain::SpawnStorageMode::SplitMonsterNpc
             : Domain::SpawnStorageMode::Unified;
}

Domain::ZoneSystemId MapFormatDetector::detectZoneSystem(
    const ZoneCodecRegistry &registry, const ZoneProbeContext &ctx,
    std::vector<std::string> &warnings, std::string *out_sidecar_rel) {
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

Domain::MapFormatProfile MapFormatDetector::probeFileHeaderAndSidecars(
    const std::filesystem::path &otbm_path, const OtbmResult &header,
    const ZoneCodecRegistry &registry, std::vector<std::string> &warnings) {
  Domain::MapFormatProfile profile;
  profile.otbm_version = Domain::otbmVersionFromRaw(header.version.otbm_version);

  const std::string stem = fromUtf8Path(otbm_path.stem());
  SpawnProbeInput spawn_in;
  spawn_in.otbm_path = otbm_path;
  spawn_in.stem = stem;
  spawn_in.otbm_version = header.version.otbm_version;
  spawn_in.header_spawn_file =
      !header.spawn_file.empty() ? header.spawn_file : header.version.spawn_file;
  spawn_in.header_monster_file = !header.monster_file.empty()
                                     ? header.monster_file
                                     : header.version.monster_file;
  spawn_in.header_npc_file =
      !header.npc_file.empty() ? header.npc_file : header.version.npc_file;
  spawn_in.has_ext_spawn_npc_file = header.version.has_ext_spawn_npc_file;
  profile.spawn_mode = detectSpawnMode(spawn_in);

  ZoneProbeContext zctx;
  zctx.otbm_path = otbm_path;
  zctx.stem = stem;
  zctx.otbm_version = header.version.otbm_version;
  zctx.header_zone_file =
      !header.zone_file.empty() ? header.zone_file : header.version.zone_file;
  zctx.warnings = &warnings;
  profile.zone_system_id = detectZoneSystem(registry, zctx, warnings);

  return profile;
}

} // namespace MapEditor::IO
