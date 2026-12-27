#include "OtbmReader.h"
#include "../Compression/GzipCodec.h"
#include "../SidecarPathUtils.h"
#include "OtbmFastOpaqueParser.h"
#include "Utils/AsciiStringUtils.h"
#include <spdlog/spdlog.h>
#include <string>
#include <vector>

namespace MapEditor::IO {
namespace {

constexpr size_t kHeaderPeekInitialBytes = 64 * 1024;
constexpr size_t kHeaderPeekMaxBytes = 16 * 1024 * 1024;

bool parseHeaderFromHandle(NodeFileReadHandle &file, OtbmResult &result,
                           bool &out_truncated) {
  out_truncated = false;
  BinaryNode *root = file.getRootNode();
  if (!root) {
    const std::string detail = file.getErrorMessage();
    result.error = detail.empty() ? "Failed to read root node"
                                  : ("Failed to read root node: " + detail);
    if (file.getErrorCode() == NodeFileError::PrematureEnd) {
      out_truncated = true;
    }
    return false;
  }

  uint8_t type = 0;
  if (!root->getU8(type)) {
    result.error = "Failed to read root node type byte";
    out_truncated = true;
    return false;
  }

  if (!isOtbmRootNodeType(type)) {
    result.error =
        "Invalid root node type: " + std::to_string(type) + " (expected 0 or 1)";
    return false;
  }

  uint32_t raw_version = 0;
  if (!root->getU32(raw_version)) {
    result.error = "Failed to read OTBM version";
    out_truncated = true;
    return false;
  }
  result.version.raw_version = raw_version;
  result.version.otbm_version = raw_version;
  if (raw_version > Domain::kOtbmVersionMax) {
    OtbmFastDetail::appendOtbmWarning(
        result.warnings, "Unsupported OTBM version " +
                             std::to_string(raw_version) +
                             ", attempting to read header anyway");
  }

  uint16_t width = 0;
  uint16_t height = 0;
  if (!root->getU16(width) || !root->getU16(height)) {
    result.error = "Failed to read map dimensions";
    out_truncated = true;
    return false;
  }
  result.version.width = width;
  result.version.height = height;

  uint32_t major = 0;
  uint32_t minor = 0;
  if (!root->getU32(major) || !root->getU32(minor)) {
    result.error = "Failed to read client version";
    out_truncated = true;
    return false;
  }

  result.version.client_version_major = major;
  result.version.client_version_minor = minor;
  result.version.client_version = minor;

  BinaryNode *mapDataNode = root->getChild();
  if (!mapDataNode) {
    if (file.getErrorCode() == NodeFileError::PrematureEnd) {
      result.error = "Truncated map data header";
      out_truncated = true;
    } else {
      result.error = "No map data node found";
    }
    return false;
  }

  {
    uint8_t mapDataType = 0;
    if (!mapDataNode->getU8(mapDataType)) {
      result.error = "Failed to read map data node type";
      out_truncated = true;
      return false;
    }
    if (mapDataType != static_cast<uint8_t>(OtbmNode::MapData)) {
      result.error = "Expected MapData node, got: " + std::to_string(mapDataType);
      return false;
    }

    auto readSidecar = [&](const char *label, std::string &res_field,
                           std::string &ver_field,
                           bool *out_accepted = nullptr) -> bool {
      if (out_accepted) {
        *out_accepted = false;
      }
      std::string value;
      if (!mapDataNode->getString(value)) {
        result.error = std::string("Truncated ") + label + " attribute string";
        out_truncated = true;
        return false;
      }
      if (!isSafeSidecarPath(value)) {
        OtbmFastDetail::appendOtbmWarning(
            result.warnings,
            std::string("Ignoring unsafe ") + label + " path '" + value + "'");
        return true;
      }
      res_field = value;
      ver_field = value;
      if (out_accepted) {
        *out_accepted = true;
      }
      return true;
    };

    bool done = false;
    uint8_t attr = 0;
    while (!done && mapDataNode->getU8(attr)) {
      switch (attr) {
      case static_cast<uint8_t>(OtbmAttribute::Description): {
        std::string desc;
        if (!mapDataNode->getString(desc)) {
          result.error = "Truncated OTBM_ATTR_DESCRIPTION string";
          out_truncated = true;
          return false;
        }
        if (!desc.empty()) {
          result.version.descriptions.push_back(desc);
          result.version.description = std::move(desc);
        }
        break;
      }
      case static_cast<uint8_t>(OtbmAttribute::ExtFile): {
        std::string ext_file;
        if (!mapDataNode->getString(ext_file)) {
          result.error = "Truncated OTBM_ATTR_EXT_FILE string";
          out_truncated = true;
          return false;
        }
        OtbmFastDetail::appendOtbmWarning(
            result.warnings,
            "Ignoring legacy OTBM_ATTR_EXT_FILE '" + ext_file + "'");
        break;
      }
      case static_cast<uint8_t>(OtbmAttribute::ExtSpawnFile): {
        if (!readSidecar("spawn file", result.spawn_file,
                         result.version.spawn_file)) {
          return false;
        }
        break;
      }
      case static_cast<uint8_t>(OtbmAttribute::ExtHouseFile): {
        if (!readSidecar("house file", result.house_file,
                         result.version.house_file)) {
          return false;
        }
        break;
      }
      case static_cast<uint8_t>(OtbmAttribute::ExtSpawnNpcFile): {
        bool accepted = false;
        if (!readSidecar("NPC spawn file", result.npc_file,
                         result.version.npc_file, &accepted)) {
          return false;
        }
        if (accepted) {
          result.version.has_ext_spawn_npc_file = true;
        }
        break;
      }
      case static_cast<uint8_t>(OtbmAttribute::ExtZoneFile): {
        bool accepted = false;
        if (!readSidecar("zone file", result.zone_file,
                         result.version.zone_file, &accepted)) {
          return false;
        }
        if (accepted) {
          result.version.has_ext_zone_file = true;
        }
        break;
      }
      default:
        OtbmFastDetail::appendOtbmWarning(
            result.warnings,
            "Unknown MapData header attribute " + std::to_string(attr) +
                "; stopping header attribute parsing");
        done = true;
        break;
      }
    }

    const bool is_v5_plus =
        (raw_version >= static_cast<uint32_t>(OtbmVersion::V5));
    const bool monster_named_spawn =
        Utils::endsWithInsensitive(result.spawn_file, "-monster.xml") ||
        Utils::endsWithInsensitive(result.spawn_file, "-monsters.xml");
    if (result.monster_file.empty() && !result.spawn_file.empty() &&
        (result.version.has_ext_spawn_npc_file ||
         (is_v5_plus && monster_named_spawn))) {
      result.monster_file = result.spawn_file;
      result.version.monster_file = result.spawn_file;
    }
  }

  result.success = true;
  return true;
}

} // namespace

OtbmResult OtbmReader::readHeader(const std::filesystem::path &path) {
  OtbmResult result;

  if (GzipCodec::isGzipFile(path)) {
    for (size_t limit = kHeaderPeekInitialBytes; limit <= kHeaderPeekMaxBytes;
         limit *= 4) {
      std::vector<uint8_t> prefix;
      std::string gz_err;
      if (!GzipCodec::decompressPrefix(path, limit, prefix, gz_err)) {
        result.error = gz_err;
        return result;
      }

      MemoryNodeFileReadHandle mem(prefix, {"OTBM", std::string(4, '\0')});
      if (!mem.isOk()) {
        result.error =
            "Failed to open compressed file: " + mem.getErrorMessage();
        return result;
      }

      OtbmResult attempt;
      attempt.is_compressed = true;
      attempt.version.is_compressed = true;
      bool truncated = false;
      if (parseHeaderFromHandle(mem, attempt, truncated)) {
        spdlog::info("OtbmReader: Compressed header read. Version: {}, Size: "
                     "{}x{}, Client: {}.{}",
                     attempt.version.otbm_version, attempt.version.width,
                     attempt.version.height,
                     attempt.version.client_version_major,
                     attempt.version.client_version_minor);
        return attempt;
      }

      if ((truncated || mem.getErrorCode() == NodeFileError::PrematureEnd) &&
          prefix.size() >= limit) {
        continue;
      }

      spdlog::error("OtbmReader: {}", attempt.error);
      return attempt;
    }

    result.error = "Compressed OTBM header exceeds peek limit";
    return result;
  }

  DiskNodeFileReadHandle file(path, {"OTBM", std::string(4, '\0')});
  if (!file.isOk()) {
    const std::string detail = file.getErrorMessage();
    result.error = detail.empty() ? "Failed to open file"
                                  : ("Failed to open file: " + detail);
    return result;
  }

  bool truncated = false;
  if (!parseHeaderFromHandle(file, result, truncated)) {
    spdlog::error("OtbmReader: {}", result.error);
    return result;
  }

  spdlog::info("OtbmReader: Header read successfully. Version: {}, Size: "
               "{}x{}, Client: {}.{}",
               result.version.otbm_version, result.version.width,
               result.version.height, result.version.client_version_major,
               result.version.client_version_minor);

  return result;
}

} // namespace MapEditor::IO
