#pragma once

#include "Domain/FormatRules.h"
#include "IO/AtomicFile.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor {
namespace Domain {
class ItemDefinitionStore;
}
namespace IO {
class ZoneCodecRegistry;

using OtbmConvertProgressCallback =
    std::function<void(int percent, const std::string &status)>;

/**
 * ID conversion mode
 */
enum class ConversionDirection {
  ServerToClient, // Server ID -> Client ID
  ClientToServer  // Client ID -> Server ID
};

/**
 * Result of binary OTBM conversion
 */
struct OtbmConvertResult {
  bool success = false;
  bool cancelled = false;
  std::string error;
  std::vector<std::string> warnings;

  size_t items_converted = 0;
  size_t items_skipped = 0;
  size_t ambiguous_client_to_server_count = 0;
};

struct OtbmConvertTarget {
  Domain::MapFormatProfile profile{};
  uint32_t items_major = 0; // 0 = use target rules default
  uint32_t items_minor = 0;
};

struct OtbmConvertOptions {
  const ZoneCodecRegistry *zone_codecs = nullptr;
  std::optional<Domain::EffectiveFormatRules> rules;
  std::optional<OtbmConvertTarget> target;
  std::filesystem::path crash_marker_path;
  AtomicFileTransaction::CrashMarkerBuilder crash_marker_builder;
  OtbmConvertProgressCallback progress;
  std::function<bool()> is_cancelled;
};

/**
 * Binary-level OTBM ID converter.
 *
 * Reads an OTBM file, swaps item IDs via OtbmIdNodeRewriter, and writes output
 * atomically (supporting progress reporting and cooperative cancellation).
 */
class OtbmIdConverter {
public:
  static OtbmConvertResult convert(
      const std::filesystem::path &input_path,
      const std::filesystem::path &output_path,
      ConversionDirection direction,
      const Domain::ItemDefinitionStore *client_data,
      const OtbmConvertOptions &options);

  static OtbmConvertResult convert(
      const std::filesystem::path &input_path,
      const std::filesystem::path &output_path,
      ConversionDirection direction,
      const Domain::ItemDefinitionStore *client_data,
      const ZoneCodecRegistry *zone_codecs = nullptr,
      const std::optional<Domain::EffectiveFormatRules> &rules = std::nullopt,
      const std::optional<OtbmConvertTarget> &target = std::nullopt);
};

} // namespace IO
} // namespace MapEditor
