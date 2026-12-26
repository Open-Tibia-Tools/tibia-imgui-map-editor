#pragma once

#include <cstdint>

namespace MapEditor::Domain {

/**
 * Canonical OTBM binary format version index stored in map headers,
 * MapFormatProfile, and client version metadata.
 * Raw values 0..4 correspond to display versions OTBM v1..v5.
 */
enum class OtbmVersion : uint32_t {
  V1 = 0,
  V2 = 1,
  V3 = 2,
  V4 = 3,
  V5 = 4,
};

inline constexpr uint32_t kOtbmVersionMin =
    static_cast<uint32_t>(OtbmVersion::V1);
inline constexpr uint32_t kOtbmVersionMax =
    static_cast<uint32_t>(OtbmVersion::V5);

[[nodiscard]] constexpr uint32_t
toRawOtbmVersion(OtbmVersion version) noexcept {
  return static_cast<uint32_t>(version);
}

[[nodiscard]] constexpr bool isOtbmVersion(uint32_t raw_version,
                                           OtbmVersion version) noexcept {
  return raw_version == toRawOtbmVersion(version);
}

/**
 * Legacy helper retained through Wave 4 for existing PropertyPanelRendererTests.
 * Prefer otbmSupportsNativeTier / otbmSupportsAttributeMap /
 * otbmSupportsClassificationTiers in new code.
 */
[[nodiscard]] constexpr bool otbmSupportsTier(uint32_t raw_version) noexcept {
  return isOtbmVersion(raw_version, OtbmVersion::V4);
}

/**
 * Native OTBM_ATTR_TIER (41) is serialized on OTBM v1..v4 and omitted on v5.
 */
[[nodiscard]] constexpr bool
otbmSupportsNativeTier(uint32_t raw_version) noexcept {
  return !isOtbmVersion(raw_version, OtbmVersion::V5);
}

/**
 * OTBM_ATTR_ATTRIBUTE_MAP (128) is supported by OTBM v4 (raw value 3) only.
 */
[[nodiscard]] constexpr bool
otbmSupportsAttributeMap(uint32_t raw_version) noexcept {
  return isOtbmVersion(raw_version, OtbmVersion::V4);
}

/**
 * Forge classification & tier support matches RME Redux
 * supportsClassificationTiers(): OTB version >= 3.60.
 */
[[nodiscard]] constexpr bool
otbmSupportsClassificationTiers(uint32_t items_major,
                                uint32_t items_minor) noexcept {
  return items_major > 3u || (items_major == 3u && items_minor >= 60u);
}

/**
 * OTBM v5 omits podium outfit attributes on save.
 */
[[nodiscard]] constexpr bool
otbmOmitsPodiumOutfit(uint32_t raw_version) noexcept {
  return isOtbmVersion(raw_version, OtbmVersion::V5);
}

} // namespace MapEditor::Domain
