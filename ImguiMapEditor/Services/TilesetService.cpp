#include "Services/TilesetService.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoodadBrush.h"
#include "IO/MaterialsXmlReader.h"
#include "IO/PaletteXmlReader.h"
#include "IO/TilesetXmlReader.h"
#include "IO/XmlUtils.h"
#include "Services/ClientDataService.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <iterator>
#include <set>
#include <spdlog/spdlog.h>
#include <string>
#include <system_error>

namespace MapEditor::Services {

namespace {

void logDoodadDataDiagnostics(const ::MapEditor::Brushes::BrushRegistry &registry,
                              const ClientDataService &clientData) {
  size_t totalDoodads = 0;
  size_t disambiguatedAliases = 0;
  size_t unresolvedLookIds = 0;
  size_t fluidWithoutSubtypeCount = 0;

  for (const auto *brush : registry.getAllBrushes()) {
    if (!brush ||
        brush->getType() != ::MapEditor::Brushes::BrushType::Doodad) {
      continue;
    }
    const auto *doodad =
        static_cast<const ::MapEditor::Brushes::DoodadBrush *>(brush);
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
    : brushRegistry_(brushRegistry) {}

TilesetService::~TilesetService() = default;

bool TilesetService::loadTilesets(const std::filesystem::path &dataPath) {
  // Look for tileset XML files in the data directory
  std::filesystem::path tilesetsPath = dataPath / "tilesets";

  std::error_code ec;
  if (!std::filesystem::exists(tilesetsPath, ec) || ec) {
    spdlog::warn("[TilesetService] Tilesets directory not found: {}",
                 Utils::toGenericUtf8Path(tilesetsPath));
    return false;
  }

  // Pass owned tilesetRegistry_ to reader
  IO::TilesetXmlReader reader(
      brushRegistry_, tilesetRegistry_,
      clientData_ ? &clientData_->getItemDefinitionStore() : nullptr);
  int loadedCount = 0;

  for (const auto &xmlFile : IO::XmlUtils::collectXmlFiles(tilesetsPath, true)) {
    if (reader.loadTilesetFile(xmlFile)) {
      loadedCount++;
    }
  }

  auto remaining = reader.takePendingPlaceholders();
  pendingPlaceholders_.insert(pendingPlaceholders_.end(),
                              std::make_move_iterator(remaining.begin()),
                              std::make_move_iterator(remaining.end()));

  spdlog::info("[TilesetService] Loaded {} tileset files", loadedCount);
  spdlog::info("[TilesetService] Total tilesets in registry: {}",
               tilesetRegistry_.getAllTilesets().size());

  loaded_ = loadedCount > 0;
  return loaded_;
}

bool TilesetService::loadPalettes(const std::filesystem::path &dataPath) {
  std::filesystem::path palettesPath = dataPath / "palettes.xml";

  std::error_code ec;
  if (!std::filesystem::exists(palettesPath, ec) || ec) {
    spdlog::warn("[TilesetService] palettes.xml not found at: {}",
                 Utils::toGenericUtf8Path(palettesPath));
    return false;
  }

  // Pass owned registries to reader
  IO::PaletteXmlReader reader(tilesetRegistry_, paletteRegistry_,
                              &brushRegistry_);
  if (!reader.load(palettesPath)) {
    spdlog::error("[TilesetService] Failed to load palettes.xml");
    return false;
  }

  spdlog::info("[TilesetService] Loaded {} palettes",
               paletteRegistry_.getPaletteNames().size());

  return true;
}

IO::MaterialsLoadReport TilesetService::loadMaterials(
    const std::filesystem::path &dataPath,
    IO::MaterialsXmlReader::BeforeTilesetsCallback beforeTilesets) {
  const auto materialsPath = dataPath / "materials.xml";
  std::error_code ec;
  if (!std::filesystem::exists(materialsPath, ec) || ec) {
    spdlog::warn("[TilesetService] materials.xml not found at: {}",
                 Utils::toGenericUtf8Path(materialsPath));
    return {};
  }

  tilesetRegistry_.clear();
  paletteRegistry_.clear();
  pendingPlaceholders_.clear();
  brushRegistry_.clearMaterials();
  brushRegistry_.setClientDataService(clientData_);

  IO::MaterialsXmlReader::DataHooks hooks{
      .load_creatures =
          [cd = clientData_](
              const std::filesystem::path &file,
              const IO::MaterialsXmlReader::DataHooks::CreatureVisitor &visit) {
            if (!cd) {
              return false;
            }
            std::vector<const Domain::CreatureType *> newlyLoaded;
            if (!cd->loadCreatureData(file, &newlyLoaded)) {
              return false;
            }
            for (const auto *creature : newlyLoaded) {
              if (creature) {
                visit(*creature);
              }
            }
            return true;
          },
      .load_items =
          [cd = clientData_](const std::filesystem::path &file) {
            return cd ? cd->loadItemData(file) : false;
          },
      .on_metaitem =
          [cd = clientData_](uint16_t id) {
            if (cd) {
              cd->getMutableItemDefinitionStore().ensureMetaItem(id);
            }
          },
      .before_tilesets = std::move(beforeTilesets),
      .item_definitions =
          clientData_ ? &clientData_->getItemDefinitionStore() : nullptr,
  };

  IO::MaterialsXmlReader reader(brushRegistry_, tilesetRegistry_,
                                paletteRegistry_, std::move(hooks));
  const auto report = reader.load(materialsPath);
  pendingPlaceholders_ = reader.takePendingPlaceholders();
  loaded_ = report.ok;
  if (loaded_ && clientData_) {
    brushRegistry_.bindGroundEquivalentIds(
        clientData_->getMutableItemDefinitionStore());
    logDoodadDataDiagnostics(brushRegistry_, *clientData_);
  }
  return report;
}

size_t TilesetService::resolveAllPlaceholders() {
  if (pendingPlaceholders_.empty()) {
    return 0;
  }

  const auto isInCollectionPalette =
      [this](const Domain::Tileset::Tileset &tileset) -> bool {
    for (const auto &paletteName : paletteRegistry_.getPaletteNames()) {
      if (!Utils::equalsIgnoreCaseAscii(paletteName, "collection") &&
          !Utils::equalsIgnoreCaseAscii(paletteName, "collections")) {
        continue;
      }
      const auto *palette = paletteRegistry_.getPalette(paletteName);
      if (!palette) {
        continue;
      }
      for (const auto *candidate : palette->getTilesets()) {
        if (candidate == &tileset) {
          return true;
        }
      }
    }
    return false;
  };

  const size_t resolved = IO::TilesetXmlReader::resolvePendingPlaceholders(
      pendingPlaceholders_, tilesetRegistry_, brushRegistry_,
      isInCollectionPalette);
  if (resolved > 0) {
    spdlog::info(
        "[TilesetService] Resolved {} deferred tileset placeholder(s)",
        resolved);
  }
  return resolved;
}

} // namespace MapEditor::Services
