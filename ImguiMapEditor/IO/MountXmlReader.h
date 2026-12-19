#pragma once

#include "Domain/MountDefinition.h"
#include <filesystem>
#include <string>
#include <vector>

namespace MapEditor::IO {

struct MountXmlResult {
    bool success = false;
    std::string error;
    std::vector<Domain::MountDefinition> mounts;
};

/**
 * Stateless reader for standard Tibia/TFS mounts.xml files.
 * Deduplicates by clientid (keeping the first entry) and sorts by clientid.
 */
class MountXmlReader {
public:
    MountXmlReader() = delete;

    [[nodiscard]] static MountXmlResult read(const std::filesystem::path& path);
};

} // namespace MapEditor::IO
