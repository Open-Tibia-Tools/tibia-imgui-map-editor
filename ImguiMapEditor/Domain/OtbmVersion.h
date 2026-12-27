#pragma once

#include <cstdint>

namespace MapEditor::Domain {

/**
 * Canonical OTBM binary container format version index stored in map headers,
 * MapFormatProfile, and client version metadata.
 * Raw values 0..5 correspond to display versions OTBM v1..v6.
 */
enum class OtbmVersion : uint32_t {
  V1 = 0,
  V2 = 1,
  V3 = 2,
  V4 = 3,
  V5 = 4,
  V6 = 5, // Canary OTBM v6 (raw_version = 5)
};

inline constexpr uint32_t kOtbmVersionMin =
    static_cast<uint32_t>(OtbmVersion::V1);
inline constexpr uint32_t kOtbmVersionMax =
    static_cast<uint32_t>(OtbmVersion::V6);

[[nodiscard]] constexpr uint32_t
toRawOtbmVersion(OtbmVersion version) noexcept {
  return static_cast<uint32_t>(version);
}

[[nodiscard]] constexpr uint32_t
toDisplayOtbmVersion(OtbmVersion version) noexcept {
  return toRawOtbmVersion(version) + 1u;
}

[[nodiscard]] constexpr bool
isValidRawOtbmVersion(uint32_t raw_version) noexcept {
  return raw_version >= kOtbmVersionMin && raw_version <= kOtbmVersionMax;
}

[[nodiscard]] constexpr OtbmVersion
otbmVersionFromRaw(uint32_t raw_version) noexcept {
  return raw_version > kOtbmVersionMax
             ? OtbmVersion::V6
             : static_cast<OtbmVersion>(raw_version);
}

[[nodiscard]] constexpr uint16_t otbmVersionBit(OtbmVersion version) noexcept {
  const uint32_t raw = toRawOtbmVersion(version);
  return raw < 16u ? static_cast<uint16_t>(1u << raw) : uint16_t{0};
}

[[nodiscard]] constexpr bool isOtbmVersion(uint32_t raw_version,
                                           OtbmVersion version) noexcept {
  return raw_version == toRawOtbmVersion(version);
}

[[nodiscard]] constexpr bool
otbmSupportsInlineWaypoints(OtbmVersion version) noexcept {
  return toRawOtbmVersion(version) >= toRawOtbmVersion(OtbmVersion::V3);
}

} // namespace MapEditor::Domain
