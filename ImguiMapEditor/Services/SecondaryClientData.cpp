#include "SecondaryClientData.h"
#include "ClientSignatureDetector.h"
#include "ClientVersionRegistry.h"
#include "ConfigService.h"
#include "IO/OtbReader.h"
#include "IO/Protobuf/AppearancesCodec.h"
#include "IO/Protobuf/CatalogContentCodec.h"
#include "IO/Protobuf/ProtobufSpriteStore.h"
#include "IO/Protobuf/ProtobufToDatConverter.h"
#include "IO/Readers/DatReaderFactory.h"
#include "ItemDefinitionResolver.h"
#include "StoragePaths.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <spdlog/spdlog.h>
#include <system_error>

namespace MapEditor::Services {

namespace {

[[nodiscard]] bool pathExists(const std::filesystem::path& path) noexcept {
    std::error_code ec;
    return std::filesystem::exists(path, ec) && !ec;
}

[[nodiscard]] bool isRegularFile(const std::filesystem::path& path) noexcept {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec) && !ec;
}

std::filesystem::path findSecondaryCatalog(const std::filesystem::path& folder) {
    for (const auto& cand : {folder / "assets" / "catalog-content.json",
                             folder / "catalog-content.json"}) {
        if (isRegularFile(cand)) {
            return cand;
        }
    }
    return {};
}

std::filesystem::path findSecondaryAppearances(const std::filesystem::path& catalog_path,
                                               const std::filesystem::path& folder,
                                               const IO::CatalogContentDocument& doc) {
    if (auto app_file = doc.appearancesFile()) {
        for (const auto& cand : {catalog_path.parent_path() / *app_file,
                                 folder / *app_file,
                                 folder / "assets" / *app_file}) {
            if (isRegularFile(cand)) {
                return cand;
            }
        }
    }
    std::error_code ec;
    std::filesystem::directory_iterator it(catalog_path.parent_path(), ec);
    for (; !ec && it != std::filesystem::directory_iterator{}; it.increment(ec)) {
        std::error_code file_ec;
        if (!it->is_regular_file(file_ec) || file_ec) continue;
        const std::string fn = Utils::toLowerAscii(Utils::fromUtf8Path(it->path().filename()));
        if ((fn.starts_with("appearances-") || fn == "appearances.dat") && fn.ends_with(".dat")) {
            return it->path();
        }
    }
    return {};
}

} // namespace

SecondaryClientResult SecondaryClientData::loadProtobufFromFolder(
    const std::filesystem::path& folder_path,
    const std::filesystem::path& catalog_path,
    const ClientVersionRegistry& registry) {
    SecondaryClientResult result;
    std::string err;

    IO::CatalogContentDocument catalog_doc;
    if (!IO::CatalogContentCodec::loadFromFile(catalog_path, catalog_doc, err)) {
        result.error = "Failed to load catalog-content.json: " + err;
        return result;
    }

    const auto appearances_path = findSecondaryAppearances(catalog_path, folder_path, catalog_doc);
    if (appearances_path.empty()) {
        result.error = "Appearances DAT file not found in Protobuf assets";
        return result;
    }

    IO::ProtobufAppearancesDocument app_doc;
    if (!IO::AppearancesCodec::loadFromFile(appearances_path, app_doc, err)) {
        result.error = "Failed to load appearances DAT: " + err;
        return result;
    }

    auto store = IO::ProtobufSpriteStore::createFromCatalogFile(catalog_path, err);
    if (!store) {
        result.error = "Failed to open Protobuf sprite store: " + err;
        return result;
    }

    IO::DatResult dat_result = IO::ProtobufToDatConverter::convert(app_doc);
    item_store_.setItems(ItemDefinitionResolver::resolve(
        Domain::ItemDataSource::Protobuf, {}, dat_result));

    uint32_t proto_version = 1525;
    for (const auto* cv : registry.getAllVersions()) {
        if (cv && cv->getDataSource() == Domain::ItemDataSource::Protobuf) {
            proto_version = cv->getVersion();
            if (cv->isDefault()) break;
        }
    }

    sprite_source_ = std::move(store);
    spr_reader_.reset();
    result.sprite_count = static_cast<size_t>(sprite_source_->getSpriteCount());
    result.item_count = item_store_.getItemTypes().size();
    result.client_version = proto_version;
    client_version_ = proto_version;
    folder_path_ = folder_path;
    loaded_ = true;
    active_ = true;
    result.success = true;

    spdlog::info("SecondaryClientData: Loaded Protobuf {} items, {} sprites (v{})",
                 result.item_count, result.sprite_count, client_version_);
    return result;
}

SecondaryClientResult SecondaryClientData::loadFromFolder(
    const std::filesystem::path& folder_path,
    const ClientVersionRegistry& registry) {
    SecondaryClientResult result;
    clear();

    spdlog::info("SecondaryClientData: Loading from folder {}", Utils::fromUtf8Path(folder_path));

    auto dat_path = folder_path / "Tibia.dat";
    if (!pathExists(dat_path)) dat_path = folder_path / "tibia.dat";
    auto spr_path = folder_path / "Tibia.spr";
    if (!pathExists(spr_path)) spr_path = folder_path / "tibia.spr";
    auto otb_path = folder_path / "items.otb";

    const auto catalog_path = findSecondaryCatalog(folder_path);
    if (!pathExists(dat_path) && !catalog_path.empty()) {
        return loadProtobufFromFolder(folder_path, catalog_path, registry);
    }

    if (!pathExists(dat_path)) {
        result.error = "Tibia.dat not found in folder";
        spdlog::error("{}", result.error);
        return result;
    }
    if (!pathExists(spr_path)) {
        result.error = "Tibia.spr not found in folder";
        spdlog::error("{}", result.error);
        return result;
    }
    const Domain::ClientVersion* profile =
        ClientSignatureDetector::detectBestProfile(folder_path, registry.getVersionsMap());
    const uint32_t detected_version = profile ? profile->getVersion()
        : ClientSignatureDetector::detectFromFolder(folder_path, registry.getVersionsMap());
    if (detected_version == 0) {
        result.error = "Could not detect client version from DAT/SPR signatures";
        spdlog::error("{}", result.error);
        return result;
    }

    if (!pathExists(otb_path) && profile) {
        const auto fallback_otb = profile->getItemMetadataPath(
            Domain::ItemDataSource::OTB, StoragePaths::getBundledDataDir());
        if (!fallback_otb.empty() && pathExists(fallback_otb)) {
            otb_path = fallback_otb;
        }
    }
    if (!pathExists(otb_path)) {
        result.error = "items.otb not found in folder";
        spdlog::error("{}", result.error);
        return result;
    }

    result.client_version = detected_version;
    spdlog::info("SecondaryClientData: Auto-detected version v{}", detected_version);

    auto otb_result = IO::OtbReader::read(otb_path);
    if (!otb_result.success) {
        result.error = "Failed to load OTB: " + otb_result.error;
        spdlog::error("{}", result.error);
        return result;
    }

    std::unique_ptr<IO::DatReaderBase> dat_reader;
    if (profile && profile->getDatFormat() != Domain::DatFormat::Unknown) {
        switch (profile->getDatFormat()) {
        case Domain::DatFormat::Format710:
            dat_reader = IO::DatReaderFactory::createForGeneration(1, detected_version);
            break;
        case Domain::DatFormat::Format74:
            dat_reader = IO::DatReaderFactory::createForGeneration(2, detected_version);
            break;
        case Domain::DatFormat::Format755:
            dat_reader = IO::DatReaderFactory::createForGeneration(3, detected_version);
            break;
        case Domain::DatFormat::Format78:
            dat_reader = IO::DatReaderFactory::createForGeneration(4, detected_version);
            break;
        case Domain::DatFormat::Format86:
            dat_reader = IO::DatReaderFactory::createForGeneration(5, 860u);
            break;
        case Domain::DatFormat::Format96:
            dat_reader = IO::DatReaderFactory::createForGeneration(5, 960u);
            break;
        case Domain::DatFormat::Format1010:
            dat_reader = IO::DatReaderFactory::createForGeneration(6, 1010u);
            break;
        case Domain::DatFormat::Format1050:
            dat_reader = IO::DatReaderFactory::createForGeneration(6, 1050u);
            break;
        case Domain::DatFormat::Format1057:
            dat_reader = IO::DatReaderFactory::createForGeneration(6, 1057u);
            break;
        case Domain::DatFormat::Unknown:
        default:
            dat_reader = IO::DatReaderFactory::create(detected_version);
            break;
        }
    } else {
        dat_reader = IO::DatReaderFactory::create(detected_version);
    }
    if (profile && dat_reader) {
        dat_reader->setFeatureOverrides(
            profile->getExtendedOverride(),
            profile->getFrameDurationsOverride(),
            profile->getFrameGroupsOverride());
    }
    auto dat_result = dat_reader->read(dat_path);
    if (!dat_result.success) {
        result.error = "Failed to load DAT: " + dat_result.error;
        spdlog::error("{}", result.error);
        return result;
    }

    const bool uses_extended_sprites = profile
        ? profile->supportsExtendedSprites()
        : (detected_version >= 960 || detected_version == 1000);
    const bool uses_transparency = profile ? profile->isTransparent() : true;
    spr_reader_ = std::make_shared<IO::SprReader>();
    auto spr_result = spr_reader_->open(spr_path, 0, uses_extended_sprites, uses_transparency);
    if (!spr_result.success) {
        result.error = "Failed to load SPR: " + spr_result.error;
        spdlog::error("{}", result.error);
        spr_reader_.reset();
        return result;
    }
    sprite_source_ = spr_reader_;
    result.sprite_count = static_cast<size_t>(spr_reader_->getSpriteCount());

    item_store_.setItems(ItemDefinitionResolver::resolve(
        Domain::ItemDataSource::OTB, otb_result.items, dat_result));

    result.item_count = item_store_.getItemTypes().size();
    client_version_ = detected_version;
    folder_path_ = folder_path;
    loaded_ = true;
    active_ = true;
    result.success = true;

    spdlog::info("SecondaryClientData: Loaded {} items, {} sprites from v{}",
                 result.item_count, result.sprite_count, detected_version);
    return result;
}

const Domain::ItemType* SecondaryClientData::getItemTypeByServerId(uint32_t server_id) const {
    return item_store_.getItemTypeByServerId(server_id);
}

void SecondaryClientData::loadSettingsFromConfig(const ConfigService& config) {
    setTintIntensity(config.get<float>("secondary.tint_intensity", 0.7f));
    setAlphaMultiplier(config.get<float>("secondary.alpha_multiplier", 1.0f));
}

void SecondaryClientData::saveSettingsToConfig(ConfigService& config) const {
    config.set("secondary.tint_intensity", tint_intensity_);
    config.set("secondary.alpha_multiplier", alpha_multiplier_);
}

void SecondaryClientData::clear() {
    loaded_ = false;
    active_ = false;
    client_version_ = 0;
    folder_path_.clear();
    item_store_.clear();
    sprite_source_.reset();
    spr_reader_.reset();
    spdlog::debug("SecondaryClientData: Cleared");
}

} // namespace MapEditor::Services
