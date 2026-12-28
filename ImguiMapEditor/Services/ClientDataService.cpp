#include "ClientDataService.h"
#include "IO/MountXmlReader.h"
#include "IO/PreviewInteractionsTomlReader.h"
#include "ItemDefinitionResolver.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <format>
#include <limits>
#include <spdlog/spdlog.h>
#include <system_error>

namespace MapEditor {
namespace Services {

namespace {

bool isRegularFile(const std::filesystem::path &p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::is_regular_file(p, ec);
}

std::filesystem::path resolveLegacyFile(
    const std::filesystem::path &client_path,
    const std::filesystem::path &configured_path,
    const std::string &configured_name,
    std::initializer_list<const char *> fallbacks) {
  if (isRegularFile(configured_path)) {
    return configured_path;
  }
  if (!configured_name.empty() && !client_path.empty()) {
    auto rel = client_path / configured_name;
    if (isRegularFile(rel)) {
      return rel;
    }
  }
  for (const char *fb : fallbacks) {
    auto cand = client_path / fb;
    if (isRegularFile(cand)) {
      return cand;
    }
  }
  return configured_path.empty() ? (client_path / *fallbacks.begin()) : configured_path;
}

std::unique_ptr<IO::DatReaderBase> createDatReaderForClient(
    const Domain::ClientVersion &cv) {
  const uint32_t ver = cv.getVersion();
  std::unique_ptr<IO::DatReaderBase> reader;

  switch (cv.getDatFormat()) {
  case Domain::DatFormat::Format710:
    reader = IO::DatReaderFactory::createForGeneration(1, ver != 0 ? ver : 710u);
    break;
  case Domain::DatFormat::Format74:
    reader = IO::DatReaderFactory::createForGeneration(2, ver != 0 ? ver : 740u);
    break;
  case Domain::DatFormat::Format755:
    reader = IO::DatReaderFactory::createForGeneration(3, ver != 0 ? ver : 755u);
    break;
  case Domain::DatFormat::Format78:
    reader = IO::DatReaderFactory::createForGeneration(4, ver != 0 ? ver : 780u);
    break;
  case Domain::DatFormat::Format86:
    reader = IO::DatReaderFactory::createForGeneration(5, 860u);
    break;
  case Domain::DatFormat::Format96:
    reader = IO::DatReaderFactory::createForGeneration(5, 960u);
    break;
  case Domain::DatFormat::Format1010:
    reader = IO::DatReaderFactory::createForGeneration(6, 1010u);
    break;
  case Domain::DatFormat::Format1050:
    reader = IO::DatReaderFactory::createForGeneration(6, 1050u);
    break;
  case Domain::DatFormat::Format1057:
    reader = IO::DatReaderFactory::createForGeneration(6, 1057u);
    break;
  case Domain::DatFormat::Unknown:
  default:
    reader = IO::DatReaderFactory::create(ver);
    break;
  }

  if (reader) {
    reader->setFeatureOverrides(
        cv.getExtendedOverride(),
        cv.getFrameDurationsOverride(),
        cv.getFrameGroupsOverride());
  }
  return reader;
}

} // namespace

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
  max_server_id_ = item_store_.getMaxServerId();
  max_client_id_ = item_store_.getMaxClientId();

  outfits_ = dat_result.outfits;
  outfits_by_id_cache_.clear();
  outfits_cache_dirty_ = true;
  outfit_index_.clear();
  outfit_flat_index_.clear();
  uint32_t max_outfit_id = 0;
  for (const auto &o : outfits_) {
    if (o.id < 65536u) {
      max_outfit_id = std::max(max_outfit_id, o.id);
    }
  }
  outfit_flat_index_.assign(static_cast<size_t>(max_outfit_id) + 1u,
                            std::numeric_limits<uint32_t>::max());
  outfit_index_.reserve(outfits_.size());
  for (size_t i = 0; i < outfits_.size(); ++i) {
    const uint32_t id = outfits_[i].id;
    if (id < outfit_flat_index_.size()) {
      outfit_flat_index_[id] = static_cast<uint32_t>(i);
    } else {
      outfit_index_[id] = i;
    }
  }
  ++catalog_epoch_;
}

ClientDataResult ClientDataService::load(
    const std::filesystem::path &client_path,
    const std::filesystem::path &item_metadata_path,
    const Domain::ClientVersion &client_version,
    Domain::ItemDataSource data_source,
    LoadProgressCallback progress,
    bool ignore_signatures) {
  ClientDataResult result;
  clear();
  data_source_ = data_source;

  if (data_source == Domain::ItemDataSource::Protobuf) {
    return loadProtobuf(client_path, client_version, std::move(progress));
  }

  const uint32_t version_num = client_version.getVersion();
  if (progress) progress(0, "Loading item database...");

  std::vector<IO::ServerItemFragment> item_definitions;
  if (data_source == Domain::ItemDataSource::DAT) {
    spdlog::info("ClientDataService: Using DAT-only mode (Client IDs as Server IDs)");
  } else if (data_source == Domain::ItemDataSource::SRV) {
    IO::SrvResult srv_result = IO::SrvReader::read(item_metadata_path);
    if (!srv_result.success) {
      result.error = "Failed to load SRV: " + srv_result.error;
      return result;
    }
    item_definitions = std::move(srv_result.items);
    result.otb_version.valid = false;
    spdlog::info("SRV loaded: {} items", item_definitions.size());
  } else {
    IO::OtbResult otb_result = IO::OtbReader::read(item_metadata_path);
    if (!otb_result.success) {
      result.error = "Failed to load OTB: " + otb_result.error;
      return result;
    }
    item_definitions = std::move(otb_result.items);
    result.otb_version = otb_result.version;
    spdlog::info("OTB loaded: {} items, version {}.{}.{}",
                 item_definitions.size(), otb_result.version.major_version,
                 otb_result.version.minor_version,
                 otb_result.version.build_number);
  }

  if (progress) progress(20, "Loading DAT...");

  const std::filesystem::path dat_path = resolveLegacyFile(
      client_path, client_version.getDatPath(), client_version.getMetadataFile(),
      {"Tibia.dat", "tibia.dat"});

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

  if (progress) progress(80, "Initializing Sprites...");
  const std::filesystem::path spr_path = resolveLegacyFile(
      client_path, client_version.getSprPath(), client_version.getSpritesFile(),
      {"Tibia.spr", "tibia.spr"});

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

  // Never overlay an OTB ServerID-indexed items.xml onto a Protobuf or DAT
  // (ClientID == ItemID) item store. Check both the sibling directory and, when
  // items.xml sits under an "items/" subdirectory (bundled pack layout), its
  // immediate parent directory.
  if (data_source_ == Domain::ItemDataSource::Protobuf ||
      data_source_ == Domain::ItemDataSource::DAT) {
    std::error_code ec_abs;
    const auto abs_xml = std::filesystem::absolute(items_xml_path, ec_abs);
    const auto &base_xml = ec_abs ? items_xml_path : abs_xml;
    const auto sibling_dir = base_xml.parent_path();
    const auto parent_dir = sibling_dir.parent_path();
    std::error_code ec_sibling;
    std::error_code ec_parent;
    const bool has_sibling_otb =
        !sibling_dir.empty() &&
        std::filesystem::is_regular_file(sibling_dir / "items.otb", ec_sibling) &&
        !ec_sibling;
    const bool in_items_subdir = Utils::equalsIgnoreCaseAscii(
        Utils::fromUtf8Path(sibling_dir.filename()), "items");
    const bool has_parent_otb =
        in_items_subdir && !parent_dir.empty() && parent_dir != sibling_dir &&
        std::filesystem::is_regular_file(parent_dir / "items.otb", ec_parent) &&
        !ec_parent;
    if (has_sibling_otb || has_parent_otb) {
      spdlog::error(
          "Refusing to load OTB-indexed '{}' (items.otb present in directory "
          "hierarchy) into a {} ClientID item catalog.",
          Utils::fromUtf8Path(items_xml_path),
          data_source_ == Domain::ItemDataSource::Protobuf ? "Protobuf" : "DAT");
      return false;
    }
  }

  auto xml_result = IO::ItemXmlReader::load(items_xml_path);
  if (!xml_result.success) {
    spdlog::warn("Failed to load items.xml: {}", xml_result.error);
    return false;
  }
  if (!xml_result.fluid_entries.empty()) {
    std::vector<Domain::FluidXmlEntry> fluid_views;
    fluid_views.reserve(xml_result.fluid_entries.size());
    for (const auto &entry : xml_result.fluid_entries) {
      fluid_views.push_back(Domain::FluidXmlEntry{
          .id = entry.id,
          .name = entry.name,
      });
    }
    if (const auto detected = Domain::detectFluidMapping(fluid_views)) {
      if (data_source_ == Domain::ItemDataSource::OTB &&
          *detected == Domain::FluidMapping::Canary) {
        spdlog::warn(
            "items.xml '{}' declares Canary sequential fluid IDs under an OTB "
            "client; keeping FluidMapping::Tfs (override manually in Map "
            "Properties if intentional).",
            Utils::fromUtf8Path(items_xml_path));
      } else {
        detected_fluid_mapping_ = *detected;
      }
    }
  }
  size_t merged_count = 0;
  size_t duplicate_xml_ids = 0;
  const bool alias_allow_pickupable =
      (data_source_ == Domain::ItemDataSource::Protobuf);
  std::unordered_set<uint32_t> seen_xml_server_ids;
  auto &items = item_store_.getItemTypes();
  for (const auto &xml_fragment : xml_result.items) {
    if (xml_fragment.server_id == 0 && xml_fragment.client_id.has_value()) {
      const auto matchingServerIds =
          item_store_.findAllByClientId(*xml_fragment.client_id);
      for (const uint32_t sid : matchingServerIds) {
        if (!seen_xml_server_ids.insert(sid).second) {
          ++duplicate_xml_ids;
          continue;
        }
        if (auto *matchItem = item_store_.getItemTypeByServerId(sid)) {
          ItemDefinitionResolver::mergeXmlOverride(*matchItem, xml_fragment,
                                                   alias_allow_pickupable);
          merged_count++;
        }
      }
      continue;
    }
    if (xml_fragment.server_id != 0 &&
        !seen_xml_server_ids.insert(xml_fragment.server_id).second) {
      ++duplicate_xml_ids;
      continue;
    }
    auto *item = item_store_.getItemTypeByServerId(xml_fragment.server_id);
    if (!item) continue;
    if (xml_fragment.server_id != 0 && xml_fragment.client_id.has_value()) {
      const auto dat_it = client_item_fragment_index_.find(xml_fragment.client_id.value());
      if (dat_it != client_item_fragment_index_.end()) {
        const auto server_it = server_item_fragment_index_.find(xml_fragment.server_id);
        if (server_it != server_item_fragment_index_.end()) {
          auto server_fragment = server_item_fragments_[server_it->second];
          server_fragment.client_id = xml_fragment.client_id.value();

          IO::DatResult remap_dat;
          remap_dat.items.push_back(client_item_fragments_[dat_it->second]);
          auto remapped = ItemDefinitionResolver::resolve(
              data_source_, std::vector<IO::ServerItemFragment>{server_fragment}, remap_dat);
          if (!remapped.empty()) {
            *item = std::move(remapped.front());
          }
        } else if (data_source_ == Domain::ItemDataSource::Protobuf ||
                   data_source_ == Domain::ItemDataSource::DAT) {
          ItemDefinitionResolver::applyDatVisualsOnly(
              *item, client_item_fragments_[dat_it->second],
              DatVisualOverwriteMode::ReplaceVisuals);
        }
      }
    }
    ItemDefinitionResolver::mergeXmlOverride(*item, xml_fragment,
                                             alias_allow_pickupable);
    merged_count++;
  }

  ItemDefinitionResolver::normalizeResolvedItemTypes(items);
  item_store_.rebuildIndexes();
  rebuildPreviewInteractions();
  max_server_id_ = item_store_.getMaxServerId();
  max_client_id_ = item_store_.getMaxClientId();
  ++catalog_epoch_;

  if (duplicate_xml_ids > 0u) {
    spdlog::warn("Skipped {} duplicate <item> override(s) in items.xml (first-wins)",
                 duplicate_xml_ids);
  }
  spdlog::info("Loaded {} items from XML, merged {} with existing types",
               xml_result.items_loaded, merged_count);
  return true;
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
  max_server_id_ = 0;
  max_client_id_ = 0;

  creatures_.clear();
  creature_map_.clear();
  monster_map_.clear();
  npc_map_.clear();
  mounts_.clear();
  mount_by_client_id_.clear();
  outfits_.clear();
  outfits_by_id_cache_.clear();
  outfits_cache_dirty_ = true;
  outfit_flat_index_.clear();
  outfit_index_.clear();
  sprite_source_.reset();
  spr_reader_.reset();
  protobuf_sprite_store_.reset();

  loaded_ = false;
  client_version_ = 0;
  ++catalog_epoch_;
}

const IO::ClientItem *ClientDataService::getOutfitData(uint32_t lookType) const {
  if (lookType < outfit_flat_index_.size()) {
    const uint32_t idx = outfit_flat_index_[lookType];
    return (idx != std::numeric_limits<uint32_t>::max()) ? &outfits_[idx] : nullptr;
  }
  auto it = outfit_index_.find(lookType);
  return (it != outfit_index_.end()) ? &outfits_[it->second] : nullptr;
}

std::vector<uint32_t> ClientDataService::getOutfitSpriteIds(uint32_t lookType) const {
  const IO::ClientItem *data = getOutfitData(lookType);
  return data ? data->sprite_ids : std::vector<uint32_t>{};
}

const std::unordered_map<uint16_t, IO::ClientItem> &
ClientDataService::getOutfits() const {
  if (outfits_cache_dirty_) {
    outfits_by_id_cache_.clear();
    outfits_by_id_cache_.reserve(outfits_.size());
    for (const auto &outfit : outfits_) {
      if (outfit.id <= std::numeric_limits<uint16_t>::max()) {
        outfits_by_id_cache_[static_cast<uint16_t>(outfit.id)] = outfit;
      }
    }
    outfits_cache_dirty_ = false;
  }
  return outfits_by_id_cache_;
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

uint16_t ClientDataService::resolveOpenedHoleId(uint16_t server_id) const noexcept {
  return preview_interactions_.resolveOpenedHole(server_id);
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

bool ClientDataService::loadMountData(const std::filesystem::path &mounts_xml_path) {
  auto result = IO::MountXmlReader::read(mounts_xml_path);
  if (!result.success) {
    spdlog::error("Failed to load mounts.xml: {}", result.error);
    return false;
  }
  mounts_ = std::move(result.mounts);
  mount_by_client_id_.clear();
  mount_by_client_id_.reserve(mounts_.size());
  for (size_t i = 0; i < mounts_.size(); ++i) {
    mount_by_client_id_.emplace(mounts_[i].client_id, i);
  }
  spdlog::info("Loaded {} mounts from {}", mounts_.size(), Utils::fromUtf8Path(mounts_xml_path));
  return true;
}

const Domain::MountDefinition *ClientDataService::getMountByClientId(uint16_t client_id) const {
  const auto it = mount_by_client_id_.find(client_id);
  return (it != mount_by_client_id_.end()) ? &mounts_[it->second] : nullptr;
}

void ClientDataService::registerOutfitData(IO::ClientItem outfit) {
  const uint32_t id = outfit.id;
  if (auto it = outfit_index_.find(id); it != outfit_index_.end()) {
    outfits_[it->second] = std::move(outfit);
  } else {
    const size_t idx = outfits_.size();
    outfits_.push_back(std::move(outfit));
    outfit_index_[id] = idx;
    if (id <= 65535u) {
      if (id >= outfit_flat_index_.size()) outfit_flat_index_.resize(id + 1u, std::numeric_limits<uint32_t>::max());
      outfit_flat_index_[id] = static_cast<uint32_t>(idx);
    }
  }
  outfits_cache_dirty_ = true;
  ++catalog_epoch_;
}

} // namespace Services
} // namespace MapEditor
