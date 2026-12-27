#pragma once
#include "Domain/ChunkedMap.h"
#include "Domain/OtbmDataTypes.h"
#include "OtbmReader.h"  // For OtbmNode, OtbmAttribute, OtbmVersion enums
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace MapEditor {
namespace Domain {
class ItemDefinitionStore;
}
namespace IO {
class ZoneCodecRegistry;

/**
 * Progress callback for OTBM writing
 */
using OtbmWriteProgressCallback = std::function<void(int percent, const std::string& status)>;

/**
 * ID conversion mode for OTBM writing
 * Conversion happens at write-time without modifying Item objects
 */
enum class OtbmConversionMode {
    None,       // Write IDs as-is (default)
    ToClient,   // Convert server_id -> client_id during write
    ToServer    // Convert client_id -> server_id during write
};

/**
 * Optional configuration for OTBM writing
 */
struct OtbmWriteOptions {
    bool use_otb_magic = false;          // true -> "\0\0\0\0", false -> "OTBM"
    bool compress_gzip = false;          // Stream GZIP output directly via zlib
    std::function<bool()> is_cancelled;  // Optional cooperative cancellation check
    const ZoneCodecRegistry* zone_codecs = nullptr;
};

/**
 * Result of OTBM writing operation
 */
struct OtbmWriteResult {
    bool success = false;
    std::string error;
    std::vector<std::string> warnings;
    bool unsupported_version_warning = false;

    size_t tiles_written = 0;
    size_t items_written = 0;
    size_t items_converted = 0;
    size_t items_skipped = 0;
    size_t invalid_generic_attrs = 0;
};

/**
 * OTBM map file writer.
 * Writes maps in OTBM binary format compatible with OT servers.
 */
class OtbmWriter {
public:
    /**
     * Write map to OTBM file (uses map.isCompressed() and "OTBM" magic).
     */
    static OtbmWriteResult write(
        const std::filesystem::path& path,
        const Domain::ChunkedMap& map,
        OtbmVersion version = OtbmVersion::V1,
        const Domain::ItemDefinitionStore* client_data = nullptr,
        OtbmConversionMode conversion_mode = OtbmConversionMode::None,
        Domain::OtbmWriteTarget waypoint_target = Domain::OtbmWriteTarget::Otbm,
        OtbmWriteProgressCallback progress = nullptr
    );

    /**
     * Write map to OTBM file with explicit options (magic, streaming gzip, cancellation).
     */
    static OtbmWriteResult write(
        const std::filesystem::path& path,
        const Domain::ChunkedMap& map,
        OtbmVersion version,
        const Domain::ItemDefinitionStore* client_data,
        OtbmConversionMode conversion_mode,
        Domain::OtbmWriteTarget waypoint_target,
        OtbmWriteProgressCallback progress,
        const OtbmWriteOptions& options
    );

    /**
     * Write associated house file.
     */
    static bool writeHouses(
        const std::filesystem::path& path,
        const Domain::ChunkedMap& map
    );

    /**
     * Write associated spawn file.
     */
    static bool writeSpawns(
        const std::filesystem::path& path,
        const Domain::ChunkedMap& map
    );

    /**
     * Write associated waypoints file.
     */
    static bool writeWaypoints(
        const std::filesystem::path& path,
        const Domain::ChunkedMap& map
    );

private:
    OtbmWriter() = delete;
};

} // namespace IO
} // namespace MapEditor
