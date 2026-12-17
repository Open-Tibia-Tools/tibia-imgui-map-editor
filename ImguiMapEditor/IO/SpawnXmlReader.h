#pragma once
#include "Domain/Spawn.h"
#include "Domain/ChunkedMap.h"
#include <cstdint>
#include <filesystem>
#include <string>

namespace MapEditor {
namespace IO {

enum class SpawnKindFilter : uint8_t {
    All = 0,
    MonstersOnly = 1,
    NpcsOnly = 2
};

class SpawnXmlReader {
public:
    struct Result {
        bool success = false;
        std::string error;
        int spawns_loaded = 0;
        int creatures_loaded = 0;
    };

    /**
     * Reads spawns from XML and populates the map.
     * Supports <spawns>/<spawn>, <monsters>/<monster>, and <npcs>/<npc>.
     */
    static Result read(const std::filesystem::path& path,
                       Domain::ChunkedMap& map,
                       SpawnKindFilter filter = SpawnKindFilter::All);
};

} // namespace IO
} // namespace MapEditor
