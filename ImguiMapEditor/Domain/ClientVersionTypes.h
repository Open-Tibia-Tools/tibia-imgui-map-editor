#pragma once

#include "Domain/OtbmVersion.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor {
namespace Domain {

enum class DatFormat : uint8_t {
  Unknown,
  Format710,
  Format74,
  Format755,
  Format78,
  Format86,
  Format96,
  Format1010,
  Format1050,
  Format1057
};

constexpr std::string_view datFormatToString(DatFormat fmt) noexcept {
  switch (fmt) {
  case DatFormat::Format710:
    return "710";
  case DatFormat::Format74:
    return "74";
  case DatFormat::Format755:
    return "755";
  case DatFormat::Format78:
    return "78";
  case DatFormat::Format86:
    return "86";
  case DatFormat::Format96:
    return "96";
  case DatFormat::Format1010:
    return "1010";
  case DatFormat::Format1050:
    return "1050";
  case DatFormat::Format1057:
    return "1057";
  case DatFormat::Unknown:
  default:
    return "";
  }
}

constexpr DatFormat datFormatFromString(std::string_view str) noexcept {
  if (str == "710" || str == "7.10") return DatFormat::Format710;
  if (str == "74" || str == "740" || str == "7.4" || str == "7.40") return DatFormat::Format74;
  if (str == "755" || str == "7.55") return DatFormat::Format755;
  if (str == "78" || str == "780" || str == "7.8" || str == "7.80") return DatFormat::Format78;
  if (str == "86" || str == "860" || str == "8.6" || str == "8.60") return DatFormat::Format86;
  if (str == "96" || str == "960" || str == "9.6" || str == "9.60") return DatFormat::Format96;
  if (str == "1010" || str == "10.10") return DatFormat::Format1010;
  if (str == "1050" || str == "10.50") return DatFormat::Format1050;
  if (str == "1057" || str == "10.57") return DatFormat::Format1057;
  return DatFormat::Unknown;
}

constexpr DatFormat datFormatForVersion(uint32_t version) noexcept {
  if (version < 710) return DatFormat::Unknown;
  if (version == 1000) return DatFormat::Format1057;
  if (version < 740) return DatFormat::Format710;
  if (version < 755) return DatFormat::Format74;
  if (version < 780) return DatFormat::Format755;
  if (version < 855) return DatFormat::Format78;
  if (version < 960) return DatFormat::Format86;
  if (version < 1010) return DatFormat::Format96;
  if (version < 1050) return DatFormat::Format1010;
  if (version < 1057) return DatFormat::Format1050;
  return DatFormat::Format1057;
}

constexpr uint8_t datGenerationForFormat(DatFormat fmt) noexcept {
  switch (fmt) {
  case DatFormat::Format710:
    return 1u;
  case DatFormat::Format74:
    return 2u;
  case DatFormat::Format755:
    return 3u;
  case DatFormat::Format78:
    return 4u;
  case DatFormat::Format86:
  case DatFormat::Format96:
    return 5u;
  case DatFormat::Format1010:
  case DatFormat::Format1050:
  case DatFormat::Format1057:
    return 6u;
  case DatFormat::Unknown:
  default:
    return 0u;
  }
}

struct DatGenerationFlags {
  bool extended = false;
  bool frame_durations = false;
  bool frame_groups = false;
};

constexpr DatFormat datFormatForGenerationFlags(
    uint8_t generation, const DatGenerationFlags &flags) noexcept {
  switch (generation) {
  case 1u:
    return DatFormat::Format710;
  case 2u:
    return DatFormat::Format74;
  case 3u:
    return DatFormat::Format755;
  case 4u:
    return DatFormat::Format78;
  case 5u:
    return flags.extended ? DatFormat::Format96 : DatFormat::Format86;
  case 6u:
    return flags.frame_groups
               ? DatFormat::Format1057
               : (flags.frame_durations ? DatFormat::Format1050
                                        : DatFormat::Format1010);
  default:
    return DatFormat::Unknown;
  }
}

struct ClientAssetDetectionResult {
  std::optional<std::string> metadata_file_name;
  std::optional<std::string> sprites_file_name;
  std::optional<uint32_t> dat_signature;
  std::optional<uint32_t> spr_signature;
  std::optional<DatFormat> dat_format;
  std::optional<bool> transparency;
  std::optional<bool> extended;
  std::optional<bool> frame_durations;
  std::optional<bool> frame_groups;
  std::vector<std::string> warnings;
};

enum class PropertyVisualState {
  Default,
  Pending,
  Undetected,
  Saved,
};

enum class ItemDataSource : uint8_t {
  OTB,
  SRV,
  DAT,
  Protobuf
};

constexpr std::string_view itemDataSourceToConfigType(ItemDataSource source) noexcept {
  switch (source) {
  case ItemDataSource::OTB:
    return "otb";
  case ItemDataSource::SRV:
    return "srv";
  case ItemDataSource::DAT:
    return "dat";
  case ItemDataSource::Protobuf:
    return "protobuf";
  default:
    return "otb";
  }
}

namespace detail {
constexpr bool iequalsAscii(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    unsigned char ca = static_cast<unsigned char>(a[i]);
    unsigned char cb = static_cast<unsigned char>(b[i]);
    if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca + ('a' - 'A'));
    if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb + ('a' - 'A'));
    if (ca != cb) return false;
  }
  return true;
}
} // namespace detail

constexpr std::optional<ItemDataSource> itemDataSourceFromConfigType(std::string_view str) noexcept {
  if (detail::iequalsAscii(str, "otb") || detail::iequalsAscii(str, "dat_otb")) {
    return ItemDataSource::OTB;
  }
  if (detail::iequalsAscii(str, "srv") || detail::iequalsAscii(str, "dat_srv")) {
    return ItemDataSource::SRV;
  }
  if (detail::iequalsAscii(str, "dat") || detail::iequalsAscii(str, "dat_only")) {
    return ItemDataSource::DAT;
  }
  if (detail::iequalsAscii(str, "protobuf") ||
      detail::iequalsAscii(str, "protobuf_only") ||
      detail::iequalsAscii(str, "protobuf_otb")) {
    return ItemDataSource::Protobuf;
  }
  return std::nullopt;
}

struct ClientTemplate {
  uint32_t version = 0;
  std::string name;
  std::string description;
  ItemDataSource data_source = ItemDataSource::OTB;
  DatFormat dat_format = DatFormat::Unknown;
  uint32_t otb_id = 0;
  uint32_t otb_major = 0;
  std::vector<uint32_t> otbm_versions;
  uint32_t dat_signature = 0;
  uint32_t spr_signature = 0;
  bool transparency = false;
  bool extended = false;
  bool frame_durations = false;
  bool frame_groups = false;
  std::string data_directory;
  std::string metadata_file;
  std::string sprites_file;
  std::string items_xml_file;
  bool is_default = false;
};

} // namespace Domain
} // namespace MapEditor
