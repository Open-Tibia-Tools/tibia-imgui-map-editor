#pragma once

#include "IO/OtCreatureXmlReader.h"
#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
}

namespace MapEditor::Domain {
class ChunkedMap;
}

namespace MapEditor::Services {

class ClientDataService;
class TilesetService;

struct CreatureImportResult {
  bool success = false;
  std::string error;
  size_t definitions_imported = 0;
  size_t monsters_imported = 0;
  size_t npcs_imported = 0;
  size_t placeholders_resolved = 0;
  size_t tileset_entries_added = 0;
  size_t map_creatures_updated = 0;
  std::vector<std::string> warnings;
};

/**
 * Coordinates importing OTServer / TFS / Canary / RME monster and NPC XML
 * definitions into ClientDataService, BrushRegistry, the "Creature" ->
 * "Imported" tileset, and re-stamping any open maps.
 */
class CreatureImportService {
public:
  struct Context {
    ClientDataService *client_data = nullptr;
    Brushes::BrushRegistry *brush_registry = nullptr;
    TilesetService *tileset_service = nullptr;
    std::span<Domain::ChunkedMap *const> open_maps{};
  };

  [[nodiscard]] static CreatureImportResult
  importFromXml(const std::filesystem::path &path, const Context &ctx);

  [[nodiscard]] static CreatureImportResult
  applyParsedDefinitions(IO::OtCreatureXmlResult parsed,
                         const std::filesystem::path &source_path,
                         const Context &ctx);

  static size_t restampMapCreatures(Domain::ChunkedMap &map,
                                    const ClientDataService &client_data);

  static size_t syncCreatureBrushesAndTilesets(
      const ClientDataService &client_data,
      Brushes::BrushRegistry *brush_registry,
      TilesetService *tileset_service,
      bool ensure_imported_tileset = true);
};

} // namespace MapEditor::Services
