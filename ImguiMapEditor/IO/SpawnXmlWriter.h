#pragma once
#include "Domain/ChunkedMap.h"
#include "IO/SpawnXmlReader.h"
#include <filesystem>

namespace MapEditor::IO {

/**
 * Writes spawn data to XML format.
 */
class SpawnXmlWriter {
public:
    /**
     * Write spawns.xml (or OTBM 5 -monster.xml / -npc.xml) file.
     * @param path Output file path
     * @param map Map containing spawn data
     * @param filter Which spawn kind/format to write
     * @return true on success
     */
    static bool write(
        const std::filesystem::path& path,
        const Domain::ChunkedMap& map,
        SpawnKindFilter filter = SpawnKindFilter::All
    );

private:
    SpawnXmlWriter() = delete;
};

} // namespace MapEditor::IO
