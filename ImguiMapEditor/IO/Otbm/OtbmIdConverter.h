#pragma once

#include "Domain/FormatRules.h"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor {
namespace Domain {
class ItemDefinitionStore;
}
namespace IO {
class ZoneCodecRegistry;

/**
 * ID conversion mode
 */
enum class ConversionDirection {
    ServerToClient,  // Server ID -> Client ID
    ClientToServer   // Client ID -> Server ID
};

/**
 * Result of binary OTBM conversion
 */
struct OtbmConvertResult {
    bool success = false;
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

/**
 * Binary-level OTBM ID converter.
 *
 * Reads an OTBM file, swaps item IDs in-place, writes to output.
 * Does NOT load items into domain objects - just swaps the raw bytes.
 */
class OtbmIdConverter {
public:
    /**
     * Convert item IDs in an OTBM file.
     *
     * @param input_path Source OTBM file
     * @param output_path Destination OTBM file
     * @param direction Conversion direction (server->client or client->server)
     * @param client_data Client data for ID lookups
     * @param zone_codecs Optional zone codec registry for tile-flag trailing bytes
     * @param rules Optional target format rules (enables target header/zone filtering)
     * @param target Optional target format profile & items version override
     * @return Conversion result with statistics
     */
    static OtbmConvertResult convert(
        const std::filesystem::path& input_path,
        const std::filesystem::path& output_path,
        ConversionDirection direction,
        const Domain::ItemDefinitionStore* client_data,
        const ZoneCodecRegistry* zone_codecs = nullptr,
        const std::optional<Domain::EffectiveFormatRules>& rules = std::nullopt,
        const std::optional<OtbmConvertTarget>& target = std::nullopt
    );
};

} // namespace IO
} // namespace MapEditor
