#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace MapEditor {
namespace IO {

/**
 * Metadata parsed from an OTClient / ObjectBuilder .otfi file (`DatSpr` block).
 */
struct OtfiMetadata {
  std::filesystem::path source_path;
  std::optional<std::string> metadata_file;
  std::optional<std::string> sprites_file;
  std::optional<bool> extended;
  std::optional<bool> transparency;
  std::optional<bool> frame_durations;
  std::optional<bool> frame_groups;
  std::optional<uint32_t> sprite_size;
  std::optional<uint32_t> sprite_data_size;

  [[nodiscard]] bool operator==(const OtfiMetadata &) const = default;
};

/**
 * Pure IO parser for .otfi client asset descriptor files.
 */
class OtfiReader {
public:
  OtfiReader() = delete;

  /**
   * Parse OTFI text content (UTF-8, optional BOM).
   * Returns std::nullopt if no valid `DatSpr` block is found or syntax is malformed.
   */
  [[nodiscard]] static std::optional<OtfiMetadata>
  parse(std::string_view text, const std::filesystem::path &source_path = {});

  /**
   * Load and parse an .otfi file from disk (bounded to 1 MiB).
   */
  [[nodiscard]] static std::optional<OtfiMetadata>
  loadFromFile(const std::filesystem::path &otfi_path);

  /**
   * Resolve the sibling .otfi path for a given .dat path (same stem, `.otfi` extension).
   */
  [[nodiscard]] static std::filesystem::path
  resolveSiblingPath(const std::filesystem::path &dat_path);
};

} // namespace IO
} // namespace MapEditor
