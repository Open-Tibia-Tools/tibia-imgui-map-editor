#include "MaterialsXmlReader.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Domain/CreatureType.h"
#include "IO/BrushXmlReader.h"
#include "IO/PaletteXmlReader.h"
#include "IO/TilesetXmlReader.h"
#include "IO/XmlUtils.h"
#include <algorithm>
#include <cctype>
#include <pugixml.hpp>
#include <spdlog/spdlog.h>

namespace MapEditor::IO {

namespace fs = std::filesystem;

namespace {

bool equalsIgnoreCase(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

void processMetaItemNode(const pugi::xml_node &node,
                         const MaterialsXmlReader::DataHooks &hooks) {
  if (!hooks.on_metaitem) {
    return;
  }
  const uint32_t id = node.attribute("id").as_uint(0);
  if (id >= 1 && id <= 65535u) {
    hooks.on_metaitem(static_cast<uint16_t>(id));
  }
}

} // namespace

MaterialsXmlReader::MaterialsXmlReader(
    Brushes::BrushRegistry &brushRegistry,
    Domain::Tileset::TilesetRegistry &tilesetRegistry,
    Domain::Palette::PaletteRegistry &paletteRegistry, DataHooks hooks)
    : brushRegistry_(brushRegistry), tilesetRegistry_(tilesetRegistry),
      paletteRegistry_(paletteRegistry), hooks_(std::move(hooks)) {}

bool MaterialsXmlReader::load(const fs::path &path) {
  if (!fs::exists(path)) {
    spdlog::error("[MaterialsXmlReader] File not found: {}", path.string());
    return false;
  }

  pugi::xml_document doc;
  std::string error;
  pugi::xml_node root = XmlUtils::loadXmlFile(path, "materials", doc, error);

  if (!root) {
    spdlog::error("[MaterialsXmlReader] {}", error);
    return false;
  }

  fs::path basePath = path.parent_path();
  loadedFiles_.clear();
  loadedFiles_.insert(fs::absolute(path).string());

  spdlog::info("[MaterialsXmlReader] Loading materials from: {}",
               path.string());

  // Process sections in dependency order
  for (pugi::xml_node child : root.children()) {
    std::string nodeName = child.name();

    if (nodeName == "borders") {
      processBordersNode(child, basePath);
    } else if (nodeName == "brushes") {
      processBrushesNode(child, basePath);
    } else if (nodeName == "creatures") {
      processCreaturesNode(child, basePath);
    } else if (nodeName == "items") {
      processItemsNode(child, basePath);
    } else if (nodeName == "metaitem") {
      processMetaItemNode(child, hooks_);
    } else if (nodeName == "tilesets") {
      processTilesetsNode(child, basePath);
    } else if (nodeName == "palettes") {
      processPalettesNode(child, basePath);
    }
  }

  spdlog::info("[MaterialsXmlReader] Materials loading complete");
  return true;
}

void MaterialsXmlReader::processBordersNode(const pugi::xml_node &node,
                                            const fs::path &basePath) {
  spdlog::debug("[MaterialsXmlReader] Processing borders section");

  processIncludes(node, basePath, [this](const fs::path &file) {
    pugi::xml_document doc;
    std::string error;
    const auto root = XmlUtils::loadXmlFile(file, "materials", doc, error);
    if (!root) {
      spdlog::warn("[MaterialsXmlReader] {}", error);
      return;
    }

    for (const auto borderNode : root.children("border")) {
      const auto borderId = borderNode.attribute("id").as_uint(0);
      if (borderId == 0) {
        continue;
      }
      if (brushRegistry_.getBorderTemplate(borderId) != nullptr) {
        spdlog::warn("[MaterialsXmlReader] Duplicate border template id {} in {}; keeping existing",
                     borderId, file.filename().string());
        continue;
      }

      Brushes::BorderBlock block;
      block.setGroup(borderNode.attribute("group").as_uint(0));
      if (equalsIgnoreCase(borderNode.attribute("type").as_string(), "optional")) {
        block.setOptional(true);
      }
      for (const auto borderItem : borderNode.children("borderitem")) {
        const auto edge = Brushes::parseEdgeName(borderItem.attribute("edge").as_string());
        const auto itemId = borderItem.attribute("item").as_uint(
            borderItem.attribute("id").as_uint(0));
        const auto chance = borderItem.attribute("chance").as_uint(1);
        if (edge != Brushes::EdgeType::None && itemId != 0) {
          block.addItem(edge, itemId, chance);
        }
      }
      brushRegistry_.registerBorderTemplate(borderId, std::move(block));
    }
  });
}

void MaterialsXmlReader::processBrushesNode(const pugi::xml_node &node,
                                            const fs::path &basePath) {
  spdlog::debug("[MaterialsXmlReader] Processing brushes section");

  BrushXmlReader reader({&brushRegistry_, nullptr});

  processIncludes(node, basePath,
                  [&reader](const fs::path &file) { reader.loadFile(file); });
}

void MaterialsXmlReader::processCreaturesNode(const pugi::xml_node &node,
                                              const fs::path &basePath) {
  spdlog::debug("[MaterialsXmlReader] Processing creatures section");

  processIncludes(node, basePath, [this](const fs::path &file) {
    if (!hooks_.load_creatures) {
      return;
    }
    hooks_.load_creatures(file, [this](const Domain::CreatureType &creature) {
      // Use creature-specific lookup to avoid name collisions with
      // non-creature brushes (e.g. creature "Bones" vs doodad "bones")
      auto *brush = brushRegistry_.getBrushForCreature(creature.name, creature.is_npc);
      if (!brush) {
        auto creatureBrush = std::make_unique<Brushes::CreatureBrush>(
            creature.name, creature.outfit, creature.is_npc);
        brush = creatureBrush.get();
        brushRegistry_.addBrush(std::move(creatureBrush));
      }
      brushRegistry_.registerCreatureBinding(creature.name, brush, creature.is_npc);
    });
  });
}

void MaterialsXmlReader::processItemsNode(const pugi::xml_node &node,
                                          const fs::path &basePath) {
  spdlog::debug("[MaterialsXmlReader] Processing items section");

  for (const auto metaNode : node.children("metaitem")) {
    processMetaItemNode(metaNode, hooks_);
  }

  processIncludes(node, basePath, [this](const fs::path &file) {
    if (hooks_.load_items) {
      hooks_.load_items(file);
    }
  });
}

void MaterialsXmlReader::processTilesetsNode(const pugi::xml_node &node,
                                             const fs::path &basePath) {
  spdlog::debug("[MaterialsXmlReader] Processing tilesets section");

  TilesetXmlReader reader(brushRegistry_, tilesetRegistry_);

  processIncludes(node, basePath, [&reader](const fs::path &file) {
    spdlog::debug("[MaterialsXmlReader] Loading tileset file: {}",
                  file.string());
    reader.loadTilesetFile(file);
  });
}

void MaterialsXmlReader::processPalettesNode(const pugi::xml_node &node,
                                             const fs::path &basePath) {
  spdlog::debug("[MaterialsXmlReader] Processing palettes section");

  PaletteXmlReader reader(tilesetRegistry_, paletteRegistry_);

  processIncludes(node, basePath, [&reader](const fs::path &file) {
    spdlog::debug("[MaterialsXmlReader] Loading palette file: {}",
                  file.string());
    reader.load(file);
  });
}

void MaterialsXmlReader::processIncludes(
    const pugi::xml_node &node, const fs::path &basePath,
    std::function<void(const fs::path &)> fileProcessor) {

  for (pugi::xml_node include : node.children("include")) {
    // Check for file include
    std::string file = include.attribute("file").as_string();
    if (!file.empty()) {
      fs::path filePath = basePath / file;
      if (fs::exists(filePath)) {
        std::string absPath = fs::absolute(filePath).string();
        if (loadedFiles_.find(absPath) == loadedFiles_.end()) {
          loadedFiles_.insert(absPath);
          fileProcessor(filePath);
        } else {
          spdlog::warn("[MaterialsXmlReader] Skipping already loaded: {}",
                       file);
        }
      } else {
        spdlog::warn("[MaterialsXmlReader] Include file not found: {}",
                     filePath.string());
      }
      continue;
    }

    // Check for folder include
    std::string folder = include.attribute("folder").as_string();
    if (!folder.empty()) {
      fs::path folderPath = basePath / folder;
      bool recursive = include.attribute("subfolders").as_bool(false);

      if (fs::exists(folderPath) && fs::is_directory(folderPath)) {
        auto files = collectXmlFiles(folderPath, recursive);
        spdlog::debug("[MaterialsXmlReader] Found {} XML files in {}",
                      files.size(), folderPath.string());

        for (const auto &xmlFile : files) {
          std::string absPath = fs::absolute(xmlFile).string();
          if (loadedFiles_.find(absPath) == loadedFiles_.end()) {
            loadedFiles_.insert(absPath);
            fileProcessor(xmlFile);
          }
        }
      } else {
        spdlog::warn("[MaterialsXmlReader] Include folder not found: {}",
                     folderPath.string());
      }
    }
  }
}

std::vector<fs::path>
MaterialsXmlReader::collectXmlFiles(const fs::path &folder, bool recursive) {

  std::vector<fs::path> result;

  try {
    if (recursive) {
      for (const auto &entry : fs::recursive_directory_iterator(folder)) {
        if (entry.is_regular_file() && entry.path().extension() == ".xml") {
          result.push_back(entry.path());
        }
      }
    } else {
      for (const auto &entry : fs::directory_iterator(folder)) {
        if (entry.is_regular_file() && entry.path().extension() == ".xml") {
          result.push_back(entry.path());
        }
      }
    }
  } catch (const fs::filesystem_error &e) {
    spdlog::error("[MaterialsXmlReader] Error scanning folder {}: {}",
                  folder.string(), e.what());
  }

  // Sort for consistent loading order
  std::sort(result.begin(), result.end());
  return result;
}

} // namespace MapEditor::IO
