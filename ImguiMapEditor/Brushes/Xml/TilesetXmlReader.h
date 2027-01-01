#pragma once

#include "Core/BrushId.h"
#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace pugi {
class xml_node;
}

namespace MapEditor::Brushes {
class BrushRegistry;
class IBrush;
}

namespace MapEditor::Domain {
class ItemDefinitionStore;
}

namespace MapEditor::Domain::Tileset {
class Tileset;
class TilesetRegistry;
} // namespace MapEditor::Domain::Tileset

namespace MapEditor::Brushes::Xml {

/**
 * Reads tileset definitions from XML files.
 *
 * New format - standalone tileset files:
 * <tileset name="Undead">
 *   <brush name="skeleton"/>
 *   <creature name="ghost"/>
 *   <item id="1234"/>
 *   <separator name="Section"/>
 * </tileset>
 *
 * Entries are flat (no category subdivision).
 * Creatures support both:
 * - Reference by name: <creature name="skeleton"/>
 * - Inline definition: <creature name="skeleton" type="monster" looktype="33"/>
 */
class TilesetXmlReader {
public:
  struct PendingPlaceholder {
    Domain::Tileset::Tileset *tileset = nullptr;
    std::string tilesetName;
    std::filesystem::path tilesetSourceFile;
    Core::BrushId placeholderBrushId = Core::InvalidBrushId;
    std::string targetBrushName;
    bool isCreature = false;
    std::optional<bool> preferNpc;
    bool collectionTileset = false;
  };

  TilesetXmlReader(Brushes::BrushRegistry &brushRegistry,
                   Domain::Tileset::TilesetRegistry &tilesetRegistry,
                   const Domain::ItemDefinitionStore *itemDefinitions = nullptr);
  ~TilesetXmlReader();

  /**
   * Load a single tileset XML file.
   * The file should have <tileset name="..."> as root.
   * @param path Path to the tileset XML file
   * @return true if loading succeeded
   */
  bool loadTilesetFile(const std::filesystem::path &path);

  void setDeferPlaceholderResolution(bool defer) noexcept {
    defer_placeholder_resolution_ = defer;
  }

  /**
   * Extract any still-unresolved placeholder references so callers can resolve
   * them after late creature/brush definitions load (e.g. map creatures.xml).
   */
  [[nodiscard]] std::vector<PendingPlaceholder> takePendingPlaceholders();

  /**
   * Resolve pending placeholder entries against the current BrushRegistry.
   * Preserves per-placeholder collection scoping and removes duplicates cleanly.
   * @return Number of placeholders resolved.
   */
  static size_t resolvePendingPlaceholders(
      std::vector<PendingPlaceholder> &pending,
      Domain::Tileset::TilesetRegistry &tilesetRegistry,
      Brushes::BrushRegistry &brushRegistry,
      const std::function<bool(const Domain::Tileset::Tileset &)>
          &isCollectionTileset = {});

private:
  struct EntryContext;

  /**
   * Parse a <tileset> node and register it.
   * @param node The tileset XML node
   * @param sourceFile Path to the source file (for saving)
   */
  void parseTilesetNode(const pugi::xml_node &node,
                        const std::filesystem::path &sourceFile);

  /**
   * Parse child entries (brush, item, creature, separator) into a tileset.
   */
  void parseEntries(const pugi::xml_node &node,
                    Domain::Tileset::Tileset &tileset,
                    bool collectionTileset,
                    std::optional<bool> defaultCreatureIsNpc);

  void parseBrushEntry(const pugi::xml_node &child, EntryContext &ctx);
  void parseItemEntry(const pugi::xml_node &child, EntryContext &ctx);
  void parseCreatureEntry(const pugi::xml_node &child, EntryContext &ctx,
                          std::optional<bool> forcedIsNpc = std::nullopt);

  void resolvePlaceholders();

  Brushes::BrushRegistry &brush_registry_;
  Domain::Tileset::TilesetRegistry &tileset_registry_;
  const Domain::ItemDefinitionStore *item_definitions_ = nullptr;
  std::unordered_set<std::string> loaded_files_;
  std::vector<PendingPlaceholder> pending_placeholders_;
  bool defer_placeholder_resolution_ = false;
};

} // namespace MapEditor::Brushes::Xml
