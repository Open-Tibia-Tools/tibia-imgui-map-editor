#pragma once
#include "Domain/ChunkedMap.h"
#include <filesystem>
#include <string>

namespace MapEditor::IO {

/**
 * Writes house data to XML format.
 */
class HouseXmlWriter {
public:
    /**
     * Write houses.xml file.
     * @param path Output file path
     * @param map Map containing house data
     * @param error_out Optional output error message on failure
     * @return true on success
     */
    static bool write(
        const std::filesystem::path& path,
        const Domain::ChunkedMap& map,
        std::string* error_out = nullptr
    );

private:
    HouseXmlWriter() = delete;
};

} // namespace MapEditor::IO
