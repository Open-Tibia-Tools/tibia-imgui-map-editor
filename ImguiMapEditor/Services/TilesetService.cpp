#include "Services/TilesetService.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Xml/MaterialsXmlReader.h"
#include "Brushes/Xml/PaletteXmlReader.h"
#include "Brushes/Xml/TilesetXmlReader.h"
#include "IO/XmlUtils.h"
#include "Services/ClientDataService.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <iterator>
#include <set>
#include <spdlog/spdlog.h>
#include <string>
#include <system_error>
#include <unordered_set>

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
        ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::DoodadBrush>(brush);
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

TilesetService::TilesetService(::MapEditor::Brushes::BrushRegistry &brushRegistry)
    : brushRegistry_(brushRegistry) {}

TilesetService::~TilesetService() = default;

void TilesetService::clear() {
  tilesetRegistry_.clear();
  paletteRegistry_.clear();
  pendingPlaceholders_.clear();
  clientData_ = nullptr;
  loaded_ = false;
  ++catalogRevision_;
}

bool TilesetService::loadTilesets(const std::filesystem::path &dataPath,
                                  const ClientDataService *targetClientData) {
  // Look for tileset XML files in the data directory
  std::filesystem::path tilesetsPath = dataPath / "tilesets";

  std::error_code ec;
  if (!std::filesystem::exists(tilesetsPath, ec) || ec) {
    spdlog::warn("[TilesetService] Tilesets directory not found: {}",
                 Utils::toGenericUtf8Path(tilesetsPath));
    return false;
  }

  const ClientDataService *effectiveClientData =
      targetClientData ? targetClientData : clientData_;
  // Pass owned tilesetRegistry_ to reader
  ::MapEditor::Brushes::Xml::TilesetXmlReader reader(
      brushRegistry_, tilesetRegistry_,
      effectiveClientData ? &effectiveClientData->getItemDefinitionStore()
                          : nullptr);
  reader.setDeferPlaceholderResolution(true);
  int loadedCount = 0;

  for (const auto &xmlFile : IO::XmlUtils::collectXmlFiles(tilesetsPath, true)) {
    if (reader.loadTilesetFile(xmlFile)) {
      loadedCount++;
    }
  }

  auto remaining = reader.takePendingPlaceholders();
  (void)::MapEditor::Brushes::Xml::TilesetXmlReader::resolvePendingPlaceholders(
      remaining, tilesetRegistry_, brushRegistry_);
  pendingPlaceholders_.insert(pendingPlaceholders_.end(),
                              std::make_move_iterator(remaining.begin()),
                              std::make_move_iterator(remaining.end()));

  spdlog::info("[TilesetService] Loaded {} tileset files", loadedCount);
  spdlog::info("[TilesetService] Total tilesets in registry: {}",
               tilesetRegistry_.size());

  loaded_ = loadedCount > 0;
  if (loaded_) {
    ++catalogRevision_;
  }
  return loaded_;
}

bool TilesetService::loadPalettes(const std::filesystem::path &dataPath) {
  std::error_code ec;
  std::vector<std::filesystem::path> paletteFiles;
  const std::filesystem::path palettesPath = dataPath / "palettes.xml";
  if (std::filesystem::is_regular_file(palettesPath, ec) && !ec) {
    paletteFiles.push_back(palettesPath);
  }
  const std::filesystem::path palettesDir = dataPath / "palettes";
  ec.clear();
  if (std::filesystem::is_directory(palettesDir, ec) && !ec) {
    for (auto &file : IO::XmlUtils::collectXmlFiles(palettesDir, false)) {
      paletteFiles.push_back(std::move(file));
    }
  }
  if (paletteFiles.empty()) {
    spdlog::warn("[TilesetService] No palettes.xml or palettes/ directory found at: {}",
                 Utils::toGenericUtf8Path(dataPath));
    return false;
  }

  ::MapEditor::Brushes::Xml::PaletteXmlReader reader(
      tilesetRegistry_, paletteRegistry_, &brushRegistry_);
  bool loadedAny = false;
  for (const auto &file : paletteFiles) {
    if (reader.load(file, dataPath)) {
      loadedAny = true;
    } else {
      spdlog::error("[TilesetService] Failed to load palette file: {}",
                    Utils::toGenericUtf8Path(file));
    }
  }
  if (!loadedAny) {
    return false;
  }

  ++catalogRevision_;
  spdlog::info("[TilesetService] Loaded {} palettes",
               paletteRegistry_.getPaletteNames().size());

  return true;
}

::MapEditor::Brushes::Xml::MaterialsLoadReport TilesetService::loadMaterials(
    const std::filesystem::path &dataPath,
    ::MapEditor::Brushes::Xml::MaterialsXmlReader::BeforeTilesetsCallback
        beforeTilesets,
    MaterialsLoadOptions options) {
  const auto materialsPath = dataPath / "materials.xml";
  std::error_code ec;
  if (!std::filesystem::exists(materialsPath, ec) || ec) {
    spdlog::warn("[TilesetService] materials.xml not found at: {}",
                 Utils::toGenericUtf8Path(materialsPath));
    return {};
  }

  ClientDataService *effectiveClientData =
      options.target_client_data ? options.target_client_data : clientData_;

  if (!options.precleared) {
    tilesetRegistry_.clear();
    paletteRegistry_.clear();
    pendingPlaceholders_.clear();
    brushRegistry_.clearMaterials();
    brushRegistry_.setClientDataService(effectiveClientData);
  }

  // Pre-seed known creature brushes after clearing so <tilesets> resolves
  // creature references in O(1) instead of creating deferred placeholders.
  if (options.skip_bundled_creatures && effectiveClientData &&
      !effectiveClientData->getCreatures().empty()) {
    const auto &creatures = effectiveClientData->getCreatures();
    for (size_t i = 0; i < creatures.size(); ++i) {
      if ((i & 0x3Fu) == 0u && options.is_cancelled &&
          options.is_cancelled()) {
        pendingPlaceholders_.clear();
        loaded_ = false;
        ++catalogRevision_;
        return {.cancelled = true};
      }
      if (const auto &creature = creatures[i]; creature) {
        (void)brushRegistry_.upsertCreatureBrush(
            creature->name, creature->outfit, creature->is_npc);
      }
    }
  }

  ::MapEditor::Brushes::Xml::MaterialsXmlReader::DataHooks hooks{
      .load_creatures =
          [cd = effectiveClientData, skip = options.skip_bundled_creatures](
              const std::filesystem::path &file,
              const ::MapEditor::Brushes::Xml::MaterialsXmlReader::DataHooks::
                  CreatureVisitor &visit) {
            if (skip || !cd) {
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
          [cd = effectiveClientData, skip = options.skip_bundled_items](
              const std::filesystem::path &file) {
            if (skip || !cd) {
              return false;
            }
            return cd->loadItemData(file);
          },
      .on_metaitem =
          [cd = effectiveClientData](uint16_t id) {
            if (cd) {
              cd->getMutableItemDefinitionStore().ensureMetaItem(id);
            }
          },
      .before_tilesets = std::move(beforeTilesets),
      .item_definitions =
          effectiveClientData ? &effectiveClientData->getItemDefinitionStore()
                              : nullptr,
      .progress = std::move(options.progress),
      .is_cancelled = std::move(options.is_cancelled),
  };

  ::MapEditor::Brushes::Xml::MaterialsXmlReader reader(
      brushRegistry_, tilesetRegistry_, paletteRegistry_, std::move(hooks));
  const auto report = reader.load(materialsPath);
  if (report.cancelled) {
    pendingPlaceholders_.clear();
    loaded_ = false;
    ++catalogRevision_;
    return report;
  }
  pendingPlaceholders_ = reader.takePendingPlaceholders();
  loaded_ = report.ok;
  if (loaded_ && effectiveClientData) {
    brushRegistry_.bindBorderMetadataToStore(
        effectiveClientData->getMutableItemDefinitionStore());
    logDoodadDataDiagnostics(brushRegistry_, *effectiveClientData);
  }
  ++catalogRevision_;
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
      if (palette->containsSourceTileset(&tileset)) {
        return true;
      }
    }
    return false;
  };

  const size_t resolved =
      ::MapEditor::Brushes::Xml::TilesetXmlReader::resolvePendingPlaceholders(
          pendingPlaceholders_, tilesetRegistry_, brushRegistry_,
          isInCollectionPalette);
  if (resolved > 0) {
    for (auto *palette : paletteRegistry_.getAllPalettes()) {
      if (palette) {
        palette->syncMergedTilesets();
      }
    }
    ++catalogRevision_;
    spdlog::info(
        "[TilesetService] Resolved {} deferred tileset placeholder(s)",
        resolved);
  }
  return resolved;
}

Domain::Tileset::Tileset *
TilesetService::ensureCreatureTileset(std::string_view tilesetName) {
  if (tilesetName.empty()) {
    return nullptr;
  }

  Domain::Palette::Palette *creaturePalette = nullptr;
  for (auto *palette : paletteRegistry_.getAllPalettes()) {
    if (palette && Utils::equalsIgnoreCaseAscii(palette->getName(), "Creature")) {
      creaturePalette = palette;
      break;
    }
  }
  if (!creaturePalette) {
    auto createdPalette =
        std::make_unique<Domain::Palette::Palette>("Creature");
    creaturePalette = createdPalette.get();
    paletteRegistry_.registerPalette(std::move(createdPalette));
    ++catalogRevision_;
  }

  for (auto *existing : creaturePalette->getTilesets()) {
    if (existing &&
        Utils::equalsIgnoreCaseAscii(existing->getName(), tilesetName)) {
      return existing;
    }
  }

  // Create a runtime-only tileset (empty sourceFile_ so auto-save never
  // overwrites bundled XML tileset files on disk).
  auto createdTileset =
      std::make_unique<Domain::Tileset::Tileset>(std::string(tilesetName));
  Domain::Tileset::Tileset *ptr = createdTileset.get();
  tilesetRegistry_.registerTileset(std::move(createdTileset));
  creaturePalette->addTileset(ptr);
  ++catalogRevision_;
  return ptr;
}

size_t TilesetService::syncUnassignedCreatureBrushes(
    const std::vector<std::unique_ptr<Domain::CreatureType>> &creatures,
    bool splitCreatures) {
  if (creatures.empty()) {
    return 0;
  }

  std::unordered_set<Core::BrushId> assignedInCreaturePalette;
  for (const auto *palette : paletteRegistry_.getAllPalettes()) {
    if (!palette ||
        !Utils::equalsIgnoreCaseAscii(palette->getName(), "Creature")) {
      continue;
    }
    for (const auto *tileset : palette->getTilesets()) {
      if (!tileset) {
        continue;
      }
      for (const auto &entry : tileset->getEntries()) {
        if (Domain::Tileset::isBrush(entry)) {
          assignedInCreaturePalette.insert(Domain::Tileset::getBrushId(entry));
        }
      }
    }
  }

  size_t added = 0;
  for (const auto &creature : creatures) {
    if (!creature || creature->name.empty()) {
      continue;
    }
    ::MapEditor::Brushes::IBrush *brush = brushRegistry_.upsertCreatureBrush(
        creature->name, creature->outfit, creature->is_npc);
    if (!brush) {
      continue;
    }
    const Core::BrushId brushId = brushRegistry_.getBrushId(brush);
    if (brushId == Core::InvalidBrushId) {
      continue;
    }
    brush->flagAsVisible();
    if (assignedInCreaturePalette.contains(brushId)) {
      continue;
    }

    const std::string_view targetName =
        (!creature->standard || creature->missing)
            ? std::string_view("Imported")
            : (splitCreatures
                   ? (creature->is_npc ? std::string_view("NPCs")
                                       : std::string_view("Monsters"))
                   : std::string_view("Others"));
    if (auto *target = ensureCreatureTileset(targetName)) {
      if (!target->containsBrushId(brushId)) {
        target->addBrushId(brushId);
        target->clearDirty();
        assignedInCreaturePalette.insert(brushId);
        ++added;
      }
    }
  }

  if (added > 0) {
    ++catalogRevision_;
    spdlog::info(
        "[TilesetService] Synced {} unassigned creature/NPC brush(es) into Creature palette",
        added);
  }
  return added;
}

} // namespace MapEditor::Services
