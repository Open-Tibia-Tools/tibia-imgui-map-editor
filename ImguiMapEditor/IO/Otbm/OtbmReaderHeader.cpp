#include "OtbmReader.h"
#include "../Compression/GzipCodec.h"
#include <filesystem>
#include <spdlog/spdlog.h>
#include <string_view>
#include <vector>

namespace MapEditor::IO {
namespace {

constexpr size_t kHeaderPeekInitialBytes = 64 * 1024;
constexpr size_t kHeaderPeekMaxBytes = 16 * 1024 * 1024;

bool isSafeHeaderSidecarPath(const std::string &path_str) {
  if (path_str.empty() || path_str.find("..") != std::string::npos) {
    return false;
  }
  const std::filesystem::path p(std::u8string_view(
      reinterpret_cast<const char8_t *>(path_str.data()), path_str.size()));
  return !p.is_absolute() && !p.has_root_directory();
}

bool parseHeaderFromHandle(NodeFileReadHandle &file, OtbmResult &result) {
  BinaryNode *root = file.getRootNode();
  if (!root) {
    result.error = "Failed to read root node";
    return false;
  }

  uint8_t type = 0;
  if (!root->getU8(type)) {
    result.error = "Failed to read root node type byte";
    return false;
  }

  if (type != static_cast<uint8_t>(OtbmNode::RootHeader)) {
    result.error =
        "Invalid root node type: " + std::to_string(type) + " (expected 0)";
    return false;
  }

  uint32_t raw_version = 0;
  if (!root->getU32(raw_version)) {
    result.error = "Failed to read OTBM version";
    return false;
  }
  result.version.raw_version = raw_version;
  const uint32_t version =
      (raw_version == 4 || raw_version == 5)
          ? static_cast<uint32_t>(OtbmVersion::V5)
          : raw_version;
  result.version.otbm_version = version;

  uint16_t width = 0;
  uint16_t height = 0;
  if (!root->getU16(width) || !root->getU16(height)) {
    result.error = "Failed to read map dimensions";
    return false;
  }
  result.version.width = width;
  result.version.height = height;

  uint32_t major = 0;
  uint32_t minor = 0;
  if (!root->getU32(major) || !root->getU32(minor)) {
    result.error = "Failed to read client version";
    return false;
  }

  result.version.client_version_major = major;
  result.version.client_version_minor = minor;
  result.version.client_version = minor;

  BinaryNode *mapDataNode = root->getChild();
  if (file.getErrorCode() == NodeFileError::PrematureEnd) {
    result.error = "Truncated map data header";
    return false;
  }

  if (mapDataNode) {
    uint8_t mapDataType = 0;
    if (mapDataNode->getU8(mapDataType) &&
        mapDataType == static_cast<uint8_t>(OtbmNode::MapData)) {
      bool done = false;
      uint8_t attr = 0;
      while (!done && mapDataNode->getU8(attr)) {
        switch (attr) {
        case static_cast<uint8_t>(OtbmAttribute::Description): {
          std::string desc;
          if (mapDataNode->getString(desc)) {
            result.version.description = desc;
          }
          break;
        }
        case static_cast<uint8_t>(OtbmAttribute::ExtSpawnFile): {
          std::string spawn;
          if (mapDataNode->getString(spawn) && isSafeHeaderSidecarPath(spawn)) {
            result.version.spawn_file = spawn;
            result.spawn_file = spawn;
            if (version == static_cast<uint32_t>(OtbmVersion::V5)) {
              result.version.monster_file = spawn;
              result.monster_file = spawn;
            }
          }
          break;
        }
        case static_cast<uint8_t>(OtbmAttribute::ExtHouseFile): {
          std::string house;
          if (mapDataNode->getString(house) && isSafeHeaderSidecarPath(house)) {
            result.version.house_file = house;
            result.house_file = house;
          }
          break;
        }
        case static_cast<uint8_t>(OtbmAttribute::ExtSpawnNpcFile): {
          std::string npc;
          if (mapDataNode->getString(npc) && isSafeHeaderSidecarPath(npc)) {
            result.version.npc_file = npc;
            result.npc_file = npc;
          }
          break;
        }
        case static_cast<uint8_t>(OtbmAttribute::ExtZoneFile): {
          std::string zone;
          if (mapDataNode->getString(zone) && isSafeHeaderSidecarPath(zone)) {
            result.version.zone_file = zone;
            result.zone_file = zone;
          }
          break;
        }
        default:
          done = true;
          break;
        }
      }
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
        result.error = "Failed to open compressed file: " + mem.getErrorMessage();
        return result;
      }

      OtbmResult attempt;
      attempt.is_compressed = true;
      attempt.version.is_compressed = true;
      if (parseHeaderFromHandle(mem, attempt)) {
        spdlog::info("OtbmReader: Compressed header read. Version: {}, Size: "
                     "{}x{}, Client: {}.{}",
                     attempt.version.otbm_version, attempt.version.width,
                     attempt.version.height, attempt.version.client_version_major,
                     attempt.version.client_version_minor);
        return attempt;
      }

      if (mem.getErrorCode() == NodeFileError::PrematureEnd &&
          prefix.size() >= limit) {
        continue;
      }

      spdlog::error("OtbmReader: {}", attempt.error);
      return attempt;
    }

    result.error = "Compressed OTBM header exceeds peek limit";
    return result;
  }

  DiskNodeFileReadHandle file(path, {"OTBM", "\0\0\0\0"});
  if (!file.isOk()) {
    result.error = "Failed to open file";
    return result;
  }

  if (!parseHeaderFromHandle(file, result)) {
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
