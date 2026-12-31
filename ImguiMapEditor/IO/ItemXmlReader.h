#pragma once
#include "IO/Loader/SourceFragments.h"
#include <cstdint>
#include <filesystem>
#include <vector>
#include <string>

namespace pugi {
    class xml_node;
}

namespace MapEditor::IO {

/**
 * Fluid entry parsed from <item id="1..99" name="..."/> in items.xml
 */
struct XmlFluidEntry {
    uint16_t id = 0;
    std::string name;
};

/**
 * Result of loading items.xml
 */
struct ItemXmlResult {
    bool success = false;
    std::string error;
    std::vector<std::string> warnings;
    std::vector<XmlItemFragment> items;
    std::vector<XmlFluidEntry> fluid_entries;
    size_t items_loaded = 0;
};

/**
 * Reads items.xml and returns game attributes as XmlItemFragments.
 */
class ItemXmlReader {
public:
    ItemXmlReader() = delete;  // Static-only class
    
    /**
     * Load items.xml into override fragments.
     * @param xml_path Path to items.xml
     * @return Result with success status, warnings, and loaded fragments
     */
    [[nodiscard]] static ItemXmlResult load(const std::filesystem::path& xml_path);

    /**
     * Collect modular <items> XML catalog paths under `base_dir`:
     * - If base_dir/materials.xml defines an <items> section, returns those
     *   manifest entries (honoring `subfolders`).
     * - Otherwise probes base_dir/items.xml and non-recursive
     *   base_dir/items/*.xml whose root element is <items>.
     */
    [[nodiscard]] static std::vector<std::filesystem::path>
    collectCandidatePaths(const std::filesystem::path& base_dir);

private:
    static void parseServerIdRangeNode(
        const pugi::xml_node& itemNode,
        ItemXmlResult& result);

    static void parseClientIdRangeNode(
        const pugi::xml_node& itemNode,
        ItemXmlResult& result);

    static void parseItemNode(
        const pugi::xml_node& itemNode,
        uint16_t id,
        std::vector<XmlItemFragment>& items,
        std::vector<std::string>& warnings);

    static void parseAttributes(
        const pugi::xml_node& itemNode,
        XmlItemFragment& item,
        std::vector<std::string>& warnings);
};

} // namespace MapEditor::IO
