#pragma once
#include "IO/Otbm/OtbmWriter.h"
#include "Domain/OtbmDataTypes.h"
#include "Services/OtbmSettings.h"
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace MapEditor {
namespace Domain {
    class ChunkedMap;
}
namespace IO {
    class ZoneCodecRegistry;
}
}

namespace MapEditor::Services {

class ClientDataService;

/**
 * Progress callback for map saving
 */
using SaveProgressCallback = std::function<void(int percent, const std::string& status)>;

/**
 * Result of map saving operation
 */
struct MapSaveResult {
    bool success = false;
    std::string error;
    std::vector<std::string> warnings;

    size_t tiles_saved = 0;
    size_t items_saved = 0;
    size_t invalid_generic_attrs = 0;
};

/**
 * Service for saving maps and associated files atomically.
 * Orchestrates OTBM, house, spawn/monster/NPC, zone, and waypoint writing.
 */
class MapSavingService {
public:
    explicit MapSavingService(ClientDataService* client_data = nullptr,
                              const OtbmSettings* otbm_settings = nullptr,
                              const IO::ZoneCodecRegistry* zone_codecs = nullptr);

    /**
     * Save map to file, auto-populating empty sidecar filenames on @p map before
     * writing OTBM so EXT_* headers match files written on disk. Restores previous
     * sidecar filenames if the save fails.
     */
    MapSaveResult save(
        const std::filesystem::path& path,
        Domain::ChunkedMap& map,
        SaveProgressCallback progress = nullptr
    );

    /**
     * Const overload for callers holding a read-only map reference.
     */
    MapSaveResult save(
        const std::filesystem::path& path,
        const Domain::ChunkedMap& map,
        SaveProgressCallback progress = nullptr
    );

    /**
     * Set whether to save house file.
     */
    void setSaveHouses(bool save) { save_houses_ = save; }

    /**
     * Set whether to save spawn file.
     */
    void setSaveSpawns(bool save) { save_spawns_ = save; }

private:
    MapSaveResult saveImpl(
        const std::filesystem::path& path,
        const Domain::ChunkedMap& map,
        SaveProgressCallback progress
    );

    ClientDataService* client_data_;
    const OtbmSettings* otbm_settings_;
    const IO::ZoneCodecRegistry* zone_codecs_ = nullptr;
    bool save_houses_ = true;
    bool save_spawns_ = true;
};

} // namespace MapEditor::Services
