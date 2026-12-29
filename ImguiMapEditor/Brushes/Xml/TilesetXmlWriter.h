#pragma once

#include <cstddef>
#include <filesystem>
#include <pugixml.hpp>

namespace MapEditor::Brushes {
class BrushRegistry;
}

namespace MapEditor::Domain::Tileset {
class Tileset;
}

namespace MapEditor::Brushes::Xml {

/**
 * Writes tileset data to XML files.
 * Saves in flat format (no categories):
 *   <tileset name="...">
 *     <brush name="..."/>
 *     <item id="..."/>
 *     <creature name="..."/>
 *     <separator name="..."/>
 *   </tileset>
 */
class TilesetXmlWriter {
public:
  /**
   * Write a tileset to an XML file.
   * @param path Destination path
   * @param tileset Tileset to write
   * @param brushRegistry Registry used to resolve Core::BrushId entries
   * @return true on success
   */
  static bool write(const std::filesystem::path &path,
                    const Domain::Tileset::Tileset &tileset,
                    const Brushes::BrushRegistry *brushRegistry);

private:
  static void writeEntry(pugi::xml_node &parent,
                         const Domain::Tileset::Tileset &tileset,
                         size_t entryIndex,
                         const Brushes::BrushRegistry *brushRegistry);
};

} // namespace MapEditor::Brushes::Xml
