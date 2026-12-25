#pragma once

#include <filesystem>
#include <initializer_list>
#include <pugixml.hpp>
#include <string>
#include <vector>

namespace MapEditor::IO {

class XmlUtils {
public:
    /**
     * Loads an XML file, checks for parse errors, and retrieves the expected root node.
     */
    static pugi::xml_node loadXmlFile(
        const std::filesystem::path& path,
        const char* rootNodeName,
        pugi::xml_document& doc,
        std::string& errorOut);

    /**
     * Loads an XML file and returns the first matching root element from rootNodeNames.
     */
    static pugi::xml_node loadXmlDocument(
        const std::filesystem::path& path,
        std::initializer_list<const char*> rootNodeNames,
        pugi::xml_document& doc,
        std::string& errorOut);

    /**
     * Collect all XML files (case-insensitive .xml extension) in a directory,
     * sorted deterministically without throwing on filesystem errors.
     */
    [[nodiscard]] static std::vector<std::filesystem::path> collectXmlFiles(
        const std::filesystem::path& folder,
        bool recursive = false);
};

} // namespace MapEditor::IO
