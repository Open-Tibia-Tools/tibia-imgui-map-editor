#include "TilesetService.h"
#include "Services/ClientDataService.h"

#include "../Brushes/BrushRegistry.h"
#include "../Brushes/Types/DoodadBrush.h"
#include "../IO/MaterialsXmlReader.h"
#include "../IO/PaletteXmlReader.h"
#include "../IO/TilesetXmlReader.h"
#include "Brushes/BorderLookupService.h"
#include "Brushes/CarpetLookupService.h"
#include "Brushes/TableLookupService.h"
#include "Brushes/WallLookupService.h"
#include <algorithm>
#include <set>
#include <spdlog/spdlog.h>
#include <string>

namespace MapEditor::Services {

namespace {

void logDoodadDataDiagnostics(const ::MapEditor::Brushes::BrushRegistry &registry,
                              const ClientDataService &clientData) {
  size_t totalDoodads = 0;
  size_t disambiguatedAliases = 0;
  size_t unresolvedLookIds = 0;
  size_t fluidWithoutSubtypeCount = 0;

  for (const auto *brush : registry.getAllBrushes()) {
    const auto *doodad =
        dynamic_cast<const ::MapEditor::Brushes::DoodadBrush *>(brush);
    if (!doodad) {
      continue;
    }
    ++totalDoodads;
    disambiguatedAliases +=
        registry.getDuplicateBrushAliases(doodad->getName()).size();

    const auto desc = doodad->getPreviewDescriptor();
    if (desc.isExplicit()) {
      const bool resolved =
          (desc.kind == ::MapEditor::Brushes::BrushPreviewKind::ServerItem)
              ? (clientData.getItemTypeByServerId(
                     static_cast<uint16_t>(desc.numericId)) != nullptr)
              : (desc.kind == ::MapEditor::Brushes::BrushPreviewKind::ClientItem
                     ? (clientData.getItemTypeByClientId(
                            static_cast<uint16_t>(desc.numericId)) != nullptr)
                     : true);
      if (!resolved) {
        ++unresolvedLookIds;
        spdlog::warn(
            "[DoodadDiagnostics] Doodad '{}' has unresolved lookid/server_lookid={}",
            doodad->getName(), desc.numericId);
      }
    }

    std::set<uint32_t> fluidIds;
    auto checkItem = [&](const ::MapEditor::Brushes::SingleItem &item) {
      if (item.subtype.has_value() || item.itemId == 0) {
        return;
      }
      if (const auto *type =
              clientData.getItemTypeByServerId(static_cast<uint16_t>(item.itemId));
          type && type->isFluidContainer()) {
        fluidIds.insert(item.itemId);
      }
    };
    for (const auto &alt : doodad->getAlternatives()) {
      for (const auto &single : alt.getSingleItems()) {
        checkItem(single);
      }
      for (const auto &comp : alt.getComposites()) {
        for (const auto &tile : comp.tiles) {
          for (const auto &item : tile.items) {
            checkItem(item);
          }
        }
      }
    }
    if (!fluidIds.empty()) {
      fluidWithoutSubtypeCount += fluidIds.size();
      std::string ids;
      for (const uint32_t id : fluidIds) {
        if (!ids.empty()) ids += ", ";
        ids += std::to_string(id);
      }
      spdlog::warn(
          "[DoodadDiagnostics] Doodad '{}' has {} fluid item(s) without subtype (ids: {}); defaulting to empty (LIQUID_NONE)",
          doodad->getName(), fluidIds.size(), ids);
    }
  }

  spdlog::info(
      "[DoodadDiagnostics] Checked {} doodad brush(es): {} duplicate alias(es), {} unresolved lookId(s), {} fluid item(s) defaulting to empty",
      totalDoodads, disambiguatedAliases, unresolvedLookIds,
      fluidWithoutSubtypeCount);
}

} // namespace

TilesetService::TilesetService(MapEditor::Brushes::BrushRegistry &brushRegistry)
    : brushRegistry_(brushRegistry),
      borderLookup_(std::make_unique<MapEditor::Services::Brushes::BorderLookupService>()),
      wallLookup_(std::make_unique<MapEditor::Services::Brushes::WallLookupService>()),
      tableLookup_(std::make_unique<MapEditor::Services::Brushes::TableLookupService>()),
      carpetLookup_(std::make_unique<MapEditor::Services::Brushes::CarpetLookupService>()) {}

TilesetService::~TilesetService() = default;

bool TilesetService::loadTilesets(const std::filesystem::path &dataPath) {
  // Look for tileset XML files in the data directory
  std::filesystem::path tilesetsPath = dataPath / "tilesets";

  if (!std::filesystem::exists(tilesetsPath)) {
    spdlog::warn("[TilesetService] Tilesets directory not found: {}",
                 tilesetsPath.string());
    return false;
  }

  // Pass owned tilesetRegistry_ to reader
  IO::TilesetXmlReader reader(brushRegistry_, tilesetRegistry_);
  int loadedCount = 0;

  // Use recursive iterator to find tilesets in subdirectories
  for (const auto &entry :
       std::filesystem::recursive_directory_iterator(tilesetsPath)) {
    if (entry.is_regular_file() && entry.path().extension() == ".xml") {
      if (reader.loadTilesetFile(entry.path())) {
        loadedCount++;
      }
    }
  }

  spdlog::info("[TilesetService] Loaded {} tileset files", loadedCount);
  spdlog::info("[TilesetService] Total tilesets in registry: {}",
               tilesetRegistry_.getAllTilesets().size());

  loaded_ = loadedCount > 0;
  return loaded_;
}

bool TilesetService::loadPalettes(const std::filesystem::path &dataPath) {
  std::filesystem::path palettesPath = dataPath / "palettes.xml";

  if (!std::filesystem::exists(palettesPath)) {
    spdlog::warn("[TilesetService] palettes.xml not found at: {}",
                 palettesPath.string());
    return false;
  }

  // Pass owned registries to reader
  IO::PaletteXmlReader reader(tilesetRegistry_, paletteRegistry_);
  if (!reader.load(palettesPath)) {
    spdlog::error("[TilesetService] Failed to load palettes.xml");
    return false;
  }

  spdlog::info("[TilesetService] Loaded {} palettes",
               paletteRegistry_.getPaletteNames().size());

  return true;
}

bool TilesetService::loadMaterials(const std::filesystem::path &dataPath) {
  const auto materialsPath = dataPath / "materials.xml";
  if (!std::filesystem::exists(materialsPath)) {
    spdlog::warn("[TilesetService] materials.xml not found at: {}",
                 materialsPath.string());
    return false;
  }

  tilesetRegistry_.clear();
  paletteRegistry_.clear();
  brushRegistry_.clearMaterials();
  brushRegistry_.setClientDataService(clientData_);

  IO::MaterialsXmlReader::DataHooks hooks{
      .load_creatures =
          [cd = clientData_](
              const std::filesystem::path &file,
              const IO::MaterialsXmlReader::DataHooks::CreatureVisitor &visit) {
            if (!cd || !cd->loadCreatureData(file)) {
              return false;
            }
            for (const auto &creature : cd->getCreatures()) {
              if (creature) {
                visit(*creature);
              }
            }
            return true;
          },
      .load_items =
          [cd = clientData_](const std::filesystem::path &file) {
            if (cd) {
              cd->loadItemData(file);
            }
          },
      .on_metaitem =
          [cd = clientData_](uint16_t id) {
            if (cd) {
              cd->getMutableItemDefinitionStore().ensureMetaItem(id);
            }
          },
  };

  IO::MaterialsXmlReader reader(brushRegistry_, tilesetRegistry_, paletteRegistry_,
                                std::move(hooks));
  loaded_ = reader.load(materialsPath);
  if (loaded_ && clientData_) {
    brushRegistry_.bindGroundEquivalentIds(
        clientData_->getMutableItemDefinitionStore());
    logDoodadDataDiagnostics(brushRegistry_, *clientData_);
  }
  return loaded_;
}

} // namespace MapEditor::Services
