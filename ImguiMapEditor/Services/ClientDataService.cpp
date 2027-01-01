#include "Services/ClientDataService.h"

#include "Domain/FluidColorMap.h"
#include "IO/ItemXmlReader.h"
#include "IO/PreviewInteractionsTomlReader.h"
#include "IO/Protobuf/ProtobufSpriteStore.h"
#include "IO/Readers/DatReaderBase.h"
#include "IO/Readers/DatReaderFactory.h"
#include "IO/SprReader.h"
#include "IO/SrvReader.h"
#include "Services/ClientProtobufLoader.h"
#include "Services/ItemDefinitionResolver.h"
#include "Services/TechnicalItemRegistry.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"

#include <exception>
#include <initializer_list>
#include <spdlog/spdlog.h>
#include <string>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace MapEditor {
namespace Services {

namespace {

[[nodiscard]] bool isRegularClientAssetFile(const std::filesystem::path &p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::is_regular_file(p, ec);
}

[[nodiscard]] std::filesystem::path resolveLegacyFile(
    const std::filesystem::path &client_path,
    const std::filesystem::path &configured_path,
    const std::string &configured_name,
    const char *default_filename) {
  // When an explicit filename is configured (e.g. "custom.dat"), match ONLY
  // that filename (case-insensitive) and fail closed if missing.
  if (!configured_name.empty()) {
    if (isRegularClientAssetFile(configured_path)) {
      return configured_path;
    }
    const auto base_dir = !configured_path.empty() ? configured_path.parent_path()
                                                   : client_path;
    const std::filesystem::path configured_rel = Utils::toUtf8Path(configured_name);
    const std::string target_name =
        !configured_path.empty()
            ? Utils::fromUtf8Path(configured_path.filename())
            : Utils::fromUtf8Path(configured_rel.filename());
    if (auto ci = Utils::findFileInDirIgnoreCase(base_dir, target_name);
        !ci.empty()) {
      return ci;
    }
    if (!client_path.empty()) {
      const auto rel = client_path / configured_rel;
      if (isRegularClientAssetFile(rel)) {
        return rel;
      }
      if (auto ci = Utils::findFileInDirIgnoreCase(
              rel.parent_path(), Utils::fromUtf8Path(rel.filename()));
          !ci.empty()) {
        return ci;
      }
    }
    return configured_path.empty() ? (client_path / configured_rel)
                                   : configured_path;
  }

  if (isRegularClientAssetFile(configured_path)) {
    return configured_path;
  }
  if (auto found = Utils::findFileInDirIgnoreCase(client_path, default_filename);
      !found.empty()) {
    return found;
  }
  return configured_path.empty() ? (client_path / default_filename)
                                 : configured_path;
}

[[nodiscard]] std::unique_ptr<IO::DatReaderBase> createDatReaderForClient(
    const Domain::ClientVersion &cv) {
  auto reader = IO::DatReaderFactory::createForFormat(cv.getDatFormat(), cv.getVersion());
  if (reader) {
    reader->setFeatureOverrides(
        cv.getExtendedOverride(),
        cv.getFrameDurationsOverride(),
        cv.getFrameGroupsOverride());
  }
  return reader;
}

[[nodiscard]] bool loadServerItemFragments(
    Domain::ItemDataSource data_source,
    const std::filesystem::path &item_metadata_path,
    std::vector<IO::ServerItemFragment> &out_items,
    ClientDataResult &result) {
  if (data_source == Domain::ItemDataSource::DAT) {
    spdlog::info("ClientDataService: Using DAT-only mode (Client IDs as Server IDs)");
    return true;
  }
  if (data_source == Domain::ItemDataSource::SRV) {
    IO::SrvResult srv_result = IO::SrvReader::read(item_metadata_path);
    if (!srv_result.success) {
      result.error = "Failed to load SRV: " + srv_result.error;
      return false;
    }
    out_items = std::move(srv_result.items);
    result.otb_version.valid = false;
    spdlog::info("SRV loaded: {} items", out_items.size());
    return true;
  }

  IO::OtbResult otb_result = IO::OtbReader::read(item_metadata_path);
  if (!otb_result.success) {
    result.error = "Failed to load OTB: " + otb_result.error;
    return false;
  }
  out_items = std::move(otb_result.items);
  result.otb_version = otb_result.version;
  spdlog::info("OTB loaded: {} items, version {}.{}.{}",
               out_items.size(), otb_result.version.major_version,
               otb_result.version.minor_version,
               otb_result.version.build_number);
  return true;
}

// Checks whether an OTB items.otb sits next to items.xml (or in its immediate
// parent directory when items.xml lives under an "items/" pack subdirectory).
[[nodiscard]] bool hasOtbInXmlHierarchy(
    const std::filesystem::path &items_xml_path) {
  std::error_code ec_abs;
  const auto abs_xml = std::filesystem::absolute(items_xml_path, ec_abs);
  const auto &base_xml = ec_abs ? items_xml_path : abs_xml;
  const auto sibling_dir = base_xml.parent_path();
  const auto parent_dir = sibling_dir.parent_path();

  const bool has_sibling_otb =
      !sibling_dir.empty() &&
      !Utils::findFileInDirIgnoreCase(sibling_dir, "items.otb").empty();
  if (has_sibling_otb) {
    return true;
  }

  const bool in_items_subdir = Utils::equalsIgnoreCaseAscii(
      Utils::fromUtf8Path(sibling_dir.filename()), "items");
  return in_items_subdir && !parent_dir.empty() && parent_dir != sibling_dir &&
         !Utils::findFileInDirIgnoreCase(parent_dir, "items.otb").empty();
}

void updateFluidMappingFromXml(
    const std::vector<IO::XmlFluidEntry> &fluid_entries,
    const std::filesystem::path &items_xml_path,
    bool uses_server_id_space,
    std::optional<Domain::FluidMapping> &detected_fluid_mapping) {
  if (fluid_entries.empty()) {
    return;
  }
  std::vector<Domain::FluidXmlEntry> fluid_views;
  fluid_views.reserve(fluid_entries.size());
  for (const auto &entry : fluid_entries) {
    fluid_views.push_back(Domain::FluidXmlEntry{
        .id = entry.id,
        .name = entry.name,
    });
  }
  if (const auto detected = Domain::detectFluidMapping(fluid_views)) {
    if (uses_server_id_space && *detected == Domain::FluidMapping::Canary) {
      spdlog::warn(
          "items.xml '{}' declares Canary sequential fluid IDs under an OTB "
          "client; keeping FluidMapping::Tfs (override manually in Map "
          "Properties if intentional).",
          Utils::fromUtf8Path(items_xml_path));
    } else {
      detected_fluid_mapping = *detected;
    }
  }
}

} // namespace

ClientDataService::ClientDataService() = default;
ClientDataService::~ClientDataService() = default;

bool ClientDataService::usesServerIdSpace() const noexcept {
  return ItemDefinitionResolver::idSpaceForSource(data_source_)
      .uses_server_id_space;
}

bool ClientDataService::usesClientIdAsItemId() const noexcept {
  return ItemDefinitionResolver::idSpaceForSource(data_source_)
      .client_id_is_authoritative;
}

const Domain::ItemType *ClientDataService::resolveItemTypeByLookId(
    uint32_t id) const {
  if (const auto *by_sid = item_store_.getItemTypeByServerId(id)) {
    return by_sid;
  }
  if (usesClientIdAsItemId()) {
    return item_store_.getItemTypeByClientId(id);
  }
  return nullptr;
}

Core::TileIndicatorType ClientDataService::classifyTechnicalItem(
    const Domain::ItemType *type,
    const ClientDataService *client_data,
    const TechnicalItemRegistry *tech_items) noexcept {
  if (!type || !tech_items) {
    return Core::TileIndicatorType::None;
  }
  const bool uses_server_ids = client_data && client_data->usesServerIdSpace();
  return tech_items->classify(type->server_id, type->client_id, uses_server_ids);
}

Core::TileIndicatorType ClientDataService::classifyTechnicalItemId(
    uint32_t item_id,
    const ClientDataService *client_data,
    const TechnicalItemRegistry *tech_items) noexcept {
  if (item_id == 0u || !tech_items) {
    return Core::TileIndicatorType::None;
  }
  const bool uses_server_ids = client_data && client_data->usesServerIdSpace();
  return tech_items->classify(item_id, 0u, uses_server_ids);
}

void ClientDataService::indexFragmentsAndStore(
    const std::vector<IO::ServerItemFragment> &server_items,
    const IO::DatResult &dat_result,
    Domain::ItemDataSource data_source) {
  server_item_fragments_ = server_items;
  server_item_fragment_index_.clear();
  server_item_fragment_index_.reserve(server_item_fragments_.size());
  for (size_t index = 0; index < server_item_fragments_.size(); ++index) {
    if (server_item_fragments_[index].server_id > 0) {
      server_item_fragment_index_[server_item_fragments_[index].server_id] = index;
    }
  }

  client_item_fragments_ = dat_result.items;
  client_item_fragment_index_.clear();
  client_item_fragment_index_.reserve(client_item_fragments_.size());
  for (size_t index = 0; index < client_item_fragments_.size(); ++index) {
    if (client_item_fragments_[index].id > 0) {
      client_item_fragment_index_[client_item_fragments_[index].id] = index;
    }
  }

  auto resolved_items =
      ItemDefinitionResolver::resolve(data_source, server_items, dat_result);
  item_store_.setItems(std::move(resolved_items));

  creature_registry_.setOutfits(dat_result.outfits);
  ++catalog_epoch_;
}

ClientDataResult ClientDataService::loadProtobuf(
    const std::filesystem::path &client_path,
    const Domain::ClientVersion &client_version,
    LoadProgressCallback progress,
    const std::function<bool()> &is_cancelled) {
  ClientDataResult result;
  auto loaded = ClientProtobufLoader::load(client_path, client_version,
                                           progress, is_cancelled);
  if (loaded.cancelled || (is_cancelled && is_cancelled())) {
    result.cancelled = true;
    result.error = "Client loading cancelled";
    return result;
  }
  if (!loaded.success) {
    result.error = std::move(loaded.error);
    return result;
  }

  protobuf_sprite_store_ = std::move(loaded.sprite_store);
  spr_reader_.reset();
  sprite_source_ = protobuf_sprite_store_;

  if (progress) progress(90, "Resolving item definitions...");
  indexFragmentsAndStore({}, loaded.dat_result, Domain::ItemDataSource::Protobuf);

  result.item_count = loaded.dat_result.items.size();
  result.outfit_count = loaded.dat_result.outfits.size();
  result.effect_count = loaded.dat_result.effects.size();
  result.missile_count = loaded.dat_result.missiles.size();
  result.sprite_count = protobuf_sprite_store_->getSpriteCount();
  result.success = true;
  loaded_ = true;
  client_version_ = client_version.getVersion();
  ++catalog_epoch_;

  spdlog::info("Protobuf client loaded: {} items, {} outfits, {} sprites ({} sheets)",
               result.item_count, result.outfit_count, result.sprite_count,
               protobuf_sprite_store_->sheetCount());
  if (progress) progress(100, "Done");
  return result;
}

ClientDataResult ClientDataService::load(
    const std::filesystem::path &client_path,
    const std::filesystem::path &item_metadata_path,
    const Domain::ClientVersion &client_version,
    Domain::ItemDataSource data_source,
    LoadProgressCallback progress,
    bool ignore_signatures,
    const std::function<bool()> &is_cancelled) {
  ClientDataResult result;
  clear();
  data_source_ = data_source;

  auto cancelled = [&]() noexcept {
    return is_cancelled && is_cancelled();
  };
  if (cancelled()) {
    result.cancelled = true;
    result.error = "Client loading cancelled";
    return result;
  }

  if (data_source == Domain::ItemDataSource::Protobuf) {
    return loadProtobuf(client_path, client_version, std::move(progress),
                        is_cancelled);
  }

  const uint32_t version_num = client_version.getVersion();
  if (progress) progress(0, "Loading item database...");

  std::vector<IO::ServerItemFragment> item_definitions;
  if (!loadServerItemFragments(data_source, item_metadata_path,
                               item_definitions, result)) {
    return result;
  }
  if (cancelled()) {
    result.cancelled = true;
    result.error = "Client loading cancelled";
    return result;
  }

  if (progress) progress(20, "Loading DAT...");

  const std::filesystem::path dat_path = resolveLegacyFile(
      client_path, client_version.getDatPath(), client_version.getMetadataFile(),
      "Tibia.dat");

  std::unique_ptr<IO::DatReaderBase> dat_reader;
  try {
    dat_reader = createDatReaderForClient(client_version);
  } catch (const std::exception &e) {
    result.error = e.what();
    return result;
  }
  if (!dat_reader) {
    result.error = "Unsupported client version: " + std::to_string(version_num);
    return result;
  }

  const uint32_t expected_dat_sig = ignore_signatures ? 0 : client_version.getDatSignature();
  IO::DatResult dat_result = dat_reader->read(dat_path, expected_dat_sig);
  if (cancelled()) {
    result.cancelled = true;
    result.error = "Client loading cancelled";
    return result;
  }
  if (!dat_result.success) {
    result.error = "Failed to read DAT file: " + dat_result.error;
    return result;
  }
  if (ignore_signatures && client_version.getDatSignature() != 0 &&
      dat_result.signature != client_version.getDatSignature()) {
    spdlog::warn("Ignoring DAT signature mismatch (expected 0x{:08X}, got 0x{:08X})",
                 client_version.getDatSignature(), dat_result.signature);
  }

  result.dat_signature = dat_result.signature;
  result.item_count = dat_result.items.size();
  result.outfit_count = dat_result.outfits.size();
  result.effect_count = dat_result.effects.size();
  result.missile_count = dat_result.missiles.size();

  if (progress) progress(60, "Merging data...");
  indexFragmentsAndStore(item_definitions, dat_result, data_source);
  if (cancelled()) {
    clear();
    result.cancelled = true;
    result.error = "Client loading cancelled";
    return result;
  }

  if (progress) progress(80, "Initializing Sprites...");
  const std::filesystem::path spr_path = resolveLegacyFile(
      client_path, client_version.getSprPath(), client_version.getSpritesFile(),
      "Tibia.spr");

  if (!spr_reader_) {
    spr_reader_ = std::make_shared<IO::SprReader>();
  }
  protobuf_sprite_store_.reset();
  sprite_source_ = spr_reader_;

  const bool spr_extended = client_version.supportsExtendedSprites();
  const uint32_t expected_spr_sig = ignore_signatures ? 0 : client_version.getSprSignature();
  auto spr_result = spr_reader_->open(spr_path, expected_spr_sig, spr_extended,
                                      client_version.isTransparent());
  if (!spr_result.success) {
    spdlog::warn("Failed to open SPR file: {}", Utils::fromUtf8Path(spr_path));
    result.error = "Failed to open SPR file: " + spr_result.error;
    return result;
  }
  if (ignore_signatures && client_version.getSprSignature() != 0 &&
      spr_result.signature != client_version.getSprSignature()) {
    spdlog::warn("Ignoring SPR signature mismatch (expected 0x{:08X}, got 0x{:08X})",
                 client_version.getSprSignature(), spr_result.signature);
  }

  result.spr_signature = spr_reader_->getSignature();
  result.sprite_count = spr_reader_->getSpriteCount();
  result.success = true;
  loaded_ = true;
  client_version_ = version_num;
  ++catalog_epoch_;

  if (progress) progress(100, "Done");
  return result;
}

bool ClientDataService::loadItemData(
    const std::filesystem::path &items_xml_path) {
  if (!loaded_) {
    spdlog::warn("Cannot load items.xml before OTB/DAT/Protobuf data");
    return false;
  }
  if (item_store_.isCatalogSealed()) {
    spdlog::error(
        "Refusing to load '{}' into sealed item catalog (would risk "
        "invalidating live ItemType* pointers).",
        Utils::fromUtf8Path(items_xml_path));
    return false;
  }

  if (usesClientIdAsItemId() && hasOtbInXmlHierarchy(items_xml_path)) {
    spdlog::error(
        "Refusing to load OTB-indexed '{}' (items.otb present in directory "
        "hierarchy) into a {} ClientID item catalog.",
        Utils::fromUtf8Path(items_xml_path),
        Domain::itemDataSourceToConfigType(data_source_));
    return false;
  }

  auto xml_result = IO::ItemXmlReader::load(items_xml_path);
  if (!xml_result.success) {
    spdlog::warn("Failed to load items.xml: {}", xml_result.error);
    return false;
  }
  updateFluidMappingFromXml(xml_result.fluid_entries, items_xml_path,
                            usesServerIdSpace(), detected_fluid_mapping_);

  size_t merged_count = 0;
  size_t duplicate_xml_ids = 0;
  const bool alias_allow_pickupable =
      (ItemDefinitionResolver::precedenceForSource(data_source_) ==
       Domain::ItemDefPrecedence::CanaryProtobuf);
  const bool client_id_authoritative = usesClientIdAsItemId();
  std::unordered_set<uint32_t> seen_xml_server_ids;
  item_store_.mutateBatch(
      [&](Domain::ItemDefinitionStore::BatchEditor &editor) {
        for (const auto &xml_fragment : xml_result.items) {
          if (xml_fragment.server_id == 0 &&
              xml_fragment.client_id.has_value()) {
            const auto matching_server_ids =
                editor.findAllByClientId(*xml_fragment.client_id);
            for (const uint32_t sid : matching_server_ids) {
              if (!seen_xml_server_ids.insert(sid).second) {
                ++duplicate_xml_ids;
                continue;
              }
              if (editor.updateByServerId(
                      sid, [&](Domain::ItemType &match_item) {
                        ItemDefinitionResolver::mergeXmlOverride(
                            match_item, xml_fragment, alias_allow_pickupable);
                      })) {
                ++merged_count;
              }
            }
            continue;
          }
          if (xml_fragment.server_id != 0 &&
              !seen_xml_server_ids.insert(xml_fragment.server_id).second) {
            ++duplicate_xml_ids;
            continue;
          }
          if (editor.updateByServerId(
                  xml_fragment.server_id, [&](Domain::ItemType &item) {
                    if (xml_fragment.server_id != 0 &&
                        xml_fragment.client_id.has_value()) {
                      const auto dat_it = client_item_fragment_index_.find(
                          xml_fragment.client_id.value());
                      if (dat_it != client_item_fragment_index_.end()) {
                        const auto server_it = server_item_fragment_index_.find(
                            xml_fragment.server_id);
                        if (server_it != server_item_fragment_index_.end()) {
                          auto server_fragment =
                              server_item_fragments_[server_it->second];
                          server_fragment.client_id =
                              xml_fragment.client_id.value();

                          IO::DatResult remap_dat;
                          remap_dat.items.push_back(
                              client_item_fragments_[dat_it->second]);
                          auto remapped = ItemDefinitionResolver::resolve(
                              data_source_,
                              std::vector<IO::ServerItemFragment>{
                                  server_fragment},
                              remap_dat);
                          if (!remapped.empty()) {
                            item = std::move(remapped.front());
                          }
                        } else if (client_id_authoritative) {
                          ItemDefinitionResolver::applyDatVisualsOnly(
                              item, client_item_fragments_[dat_it->second],
                              DatVisualOverwriteMode::ReplaceVisuals);
                        }
                      }
                    }
                    ItemDefinitionResolver::mergeXmlOverride(
                        item, xml_fragment, alias_allow_pickupable);
                  })) {
            ++merged_count;
          }
        }

        editor.forEach([](Domain::ItemType &item) {
          ItemDefinitionResolver::normalizeResolvedItemType(item);
        });
      });

  rebuildPreviewInteractions();
  ++catalog_epoch_;

  if (duplicate_xml_ids > 0u) {
    spdlog::warn("Skipped {} duplicate <item> override(s) in items.xml (first-wins)",
                 duplicate_xml_ids);
  }
  spdlog::info("Loaded {} items from XML, merged {} with existing types",
               xml_result.items_loaded, merged_count);
  return true;
}

void ClientDataService::setItems(std::vector<Domain::ItemType> items) {
  item_store_.setItems(std::move(items));
  rebuildPreviewInteractions();
  ++catalog_epoch_;
}

void ClientDataService::sealCatalog() {
  item_store_.sealCatalog();
  server_item_fragments_.clear();
  server_item_fragments_.shrink_to_fit();
  std::unordered_map<uint32_t, size_t>().swap(server_item_fragment_index_);
  client_item_fragments_.clear();
  client_item_fragments_.shrink_to_fit();
  std::unordered_map<uint32_t, size_t>().swap(client_item_fragment_index_);
}

void ClientDataService::clear() {
  item_store_.clear();
  door_toggle_map_.clear();
  preview_interaction_config_ = Domain::PreviewInteractionConfig::makeAttributeDefaults();
  preview_interactions_.clear();
  server_item_fragments_.clear();
  server_item_fragment_index_.clear();
  client_item_fragments_.clear();
  client_item_fragment_index_.clear();
  data_source_ = Domain::ItemDataSource::OTB;
  detected_fluid_mapping_.reset();

  creature_registry_.clear();
  sprite_source_.reset();
  spr_reader_.reset();
  protobuf_sprite_store_.reset();

  loaded_ = false;
  client_version_ = 0;
  ++catalog_epoch_;
}

bool ClientDataService::loadCreatureData(
    const std::filesystem::path &creatures_xml_path,
    std::vector<const Domain::CreatureType *> *out_loaded,
    bool standard) {
  if (!creature_registry_.loadCreatureData(creatures_xml_path, out_loaded,
                                           standard, loaded_)) {
    return false;
  }
  ++catalog_epoch_;
  return true;
}

Domain::CreatureType *ClientDataService::upsertCreatureType(
    const Domain::CreatureType &def, bool standard) {
  auto *stored = creature_registry_.upsertCreatureType(def, standard, loaded_);
  if (stored) {
    ++catalog_epoch_;
  }
  return stored;
}

Domain::CreatureType *ClientDataService::addMissingCreatureType(
    const std::string &name, bool isNpc) {
  const auto res = creature_registry_.addMissingCreatureType(name, isNpc);
  if (res.inserted) {
    ++catalog_epoch_;
  }
  return res.creature;
}

bool ClientDataService::loadMountData(
    const std::filesystem::path &mounts_xml_path) {
  return creature_registry_.loadMountData(mounts_xml_path);
}

void ClientDataService::registerOutfitData(IO::ClientItem outfit) {
  creature_registry_.registerOutfitData(std::move(outfit));
  ++catalog_epoch_;
}

void ClientDataService::registerDoorToggleMapping(uint16_t from_id, uint16_t to_id) {
  if (from_id != 0 && to_id != 0 && from_id != to_id) {
    door_toggle_map_.try_emplace(from_id, to_id);
    preview_interactions_.registerDoorOrWindowToggle(from_id, to_id);
  }
}

void ClientDataService::registerDoorTogglePair(uint16_t id_a, uint16_t id_b) {
  registerDoorToggleMapping(id_a, id_b);
  registerDoorToggleMapping(id_b, id_a);
}

uint16_t ClientDataService::resolveToggledDoorId(uint16_t server_id) const {
  if (server_id == 0) {
    return 0;
  }
  if (const auto it = door_toggle_map_.find(server_id);
      it != door_toggle_map_.end()) {
    return it->second;
  }
  return preview_interactions_.resolveDoorOrWindowToggle(server_id);
}

bool ClientDataService::loadPreviewItemsToml(
    const std::filesystem::path &toml_path,
    bool layer_on_existing) {
  const Domain::PreviewInteractionConfig base =
      layer_on_existing
          ? preview_interaction_config_
          : Domain::PreviewInteractionConfig::makeAttributeDefaults();
  auto loaded = IO::PreviewInteractionsTomlReader::loadFromFile(toml_path, base);
  if (!loaded.success) {
    spdlog::warn("[ClientDataService] Failed to load preview_items.toml: {}",
                 loaded.error);
    rebuildPreviewInteractions();
    return false;
  }
  for (const auto &w : loaded.warnings) {
    spdlog::warn("[PreviewItemsToml] {}", w);
  }
  preview_interaction_config_ = std::move(loaded.config);
  rebuildPreviewInteractions();
  return true;
}

void ClientDataService::setPreviewInteractionConfig(
    Domain::PreviewInteractionConfig config) {
  preview_interaction_config_ = std::move(config);
  rebuildPreviewInteractions();
}

void ClientDataService::rebuildPreviewInteractions() {
  preview_interactions_.rebuild(item_store_, preview_interaction_config_,
                                door_toggle_map_);
}

} // namespace Services
} // namespace MapEditor
