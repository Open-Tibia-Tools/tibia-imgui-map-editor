#include "SecondaryClientData.h"
#include "ClientAssetDetector.h"
#include "ClientSignatureDetector.h"
#include "ClientVersionRegistry.h"
#include "ConfigService.h"
#include "IO/OtbReader.h"
#include "IO/SrvReader.h"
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

} // namespace

SecondaryClientRegistrySnapshot SecondaryClientRegistrySnapshot::capture(
    const ClientVersionRegistry& registry) {
    SecondaryClientRegistrySnapshot snap;
    snap.versions = registry.getVersionsMap();
    snap.bundled_data_dir = registry.getStoragePaths().getBundledDataDir();
    return snap;
}

SecondaryClientResult SecondaryClientData::loadProtobufFromFolder(
    const std::filesystem::path& folder_path,
    const std::filesystem::path& catalog_path,
    const SecondaryClientRegistrySnapshot& registry_snapshot,
    const std::function<bool()>& is_cancelled) {
    SecondaryClientResult result;
    auto cancelled = [&]() noexcept {
        return is_cancelled && is_cancelled();
    };
    if (cancelled()) {
        result.cancelled = true;
        result.error = "Secondary client loading cancelled";
        return result;
    }

    std::string err;

    IO::CatalogContentDocument catalog_doc;
    if (!IO::CatalogContentCodec::loadFromFile(catalog_path, catalog_doc, err)) {
        result.error = "Failed to load catalog-content.json: " + err;
        return result;
    }
    std::vector<std::string> catalog_warnings;
    if (!catalog_doc.validate(catalog_warnings, err)) {
        result.error = "Invalid catalog-content.json: " + err;
        return result;
    }
    if (cancelled()) {
        result.cancelled = true;
        result.error = "Secondary client loading cancelled";
        return result;
    }

    const auto appearances_path =
        IO::CatalogContentCodec::findAppearancesPath(catalog_path, folder_path, catalog_doc);
    if (appearances_path.empty()) {
        result.error = "Appearances DAT file not found in Protobuf assets";
        return result;
    }

    IO::ProtobufAppearancesDocument app_doc;
    if (!IO::AppearancesCodec::loadFromFile(appearances_path, app_doc, err)) {
        result.error = "Failed to load appearances DAT: " + err;
        return result;
    }
    if (cancelled()) {
        result.cancelled = true;
        result.error = "Secondary client loading cancelled";
        return result;
    }

    auto store = IO::ProtobufSpriteStore::createFromCatalogFile(catalog_path, err);
    if (!store) {
        result.error = "Failed to open Protobuf sprite store: " + err;
        return result;
    }
    if (cancelled()) {
        result.cancelled = true;
        result.error = "Secondary client loading cancelled";
        return result;
    }

    IO::DatResult dat_result = IO::ProtobufToDatConverter::convert(app_doc);
    item_store_.setItems(ItemDefinitionResolver::resolve(
        Domain::ItemDataSource::Protobuf, {}, dat_result));

    uint32_t proto_version = 1525;
    for (const auto& [_, cv] : registry_snapshot.versions) {
        if (cv.getDataSource() == Domain::ItemDataSource::Protobuf) {
            proto_version = cv.getVersion();
            if (cv.isDefault()) break;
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
    return loadFromFolder(
        folder_path, SecondaryClientRegistrySnapshot::capture(registry));
}

SecondaryClientResult SecondaryClientData::loadFromFolder(
    const std::filesystem::path& folder_path,
    const SecondaryClientRegistrySnapshot& registry_snapshot,
    const std::function<bool()>& is_cancelled) {
    SecondaryClientResult result;
    clear();

    auto cancelled = [&]() noexcept {
        return is_cancelled && is_cancelled();
    };
    if (cancelled()) {
        result.cancelled = true;
        result.error = "Secondary client loading cancelled";
        return result;
    }

    spdlog::info("SecondaryClientData: Loading from folder {}", Utils::fromUtf8Path(folder_path));

    const auto hints = ClientAssetDetector::buildHintSnapshot(
        registry_snapshot.versions, {});
    const auto detected = ClientAssetDetector::detectDetailed(
        folder_path, {}, {}, hints, registry_snapshot.bundled_data_dir);
    if (detected.detected_source == Domain::ItemDataSource::Protobuf) {
        const auto catalog_path =
            detected.base.sprites_file_name.has_value()
                ? (folder_path / Utils::toUtf8Path(*detected.base.sprites_file_name))
                : IO::CatalogContentCodec::findCatalogPath(folder_path);
        const auto resolved_catalog =
            pathExists(catalog_path)
                ? catalog_path
                : IO::CatalogContentCodec::findCatalogPath(folder_path);
        if (!resolved_catalog.empty()) {
            return loadProtobufFromFolder(folder_path, resolved_catalog,
                                          registry_snapshot, is_cancelled);
        }
    }

    auto resolveDetectedFile = [&](const std::optional<std::string>& detected_name,
                                   const char* fallback_name) -> std::filesystem::path {
        if (detected_name && !detected_name->empty()) {
            const auto rel = folder_path / Utils::toUtf8Path(*detected_name);
            if (pathExists(rel)) return rel;
            if (auto ci = Utils::findFileInDirIgnoreCase(
                    rel.parent_path(), Utils::fromUtf8Path(rel.filename()));
                !ci.empty()) {
                return ci;
            }
        }
        return Utils::findFileInDirIgnoreCase(folder_path, fallback_name);
    };

    const auto dat_path =
        resolveDetectedFile(detected.base.metadata_file_name, "Tibia.dat");
    const auto spr_path =
        resolveDetectedFile(detected.base.sprites_file_name, "Tibia.spr");
    const auto catalog_path = IO::CatalogContentCodec::findCatalogPath(folder_path);
    if (dat_path.empty() && !catalog_path.empty()) {
        return loadProtobufFromFolder(folder_path, catalog_path,
                                      registry_snapshot, is_cancelled);
    }

    if (dat_path.empty() || !pathExists(dat_path)) {
        result.error = "Tibia.dat not found in folder";
        spdlog::error("{}", result.error);
        return result;
    }
    if (spr_path.empty() || !pathExists(spr_path)) {
        result.error = "Tibia.spr not found in folder";
        spdlog::error("{}", result.error);
        return result;
    }
    const Domain::ClientVersion* profile =
        ClientSignatureDetector::detectBestProfile(folder_path, registry_snapshot.versions);
    const uint32_t detected_version = profile ? profile->getVersion()
        : ClientSignatureDetector::detectFromFolder(folder_path, registry_snapshot.versions);
    if (detected_version == 0) {
        result.error = "Could not detect client version from DAT/SPR signatures";
        spdlog::error("{}", result.error);
        return result;
    }

    std::filesystem::path db_path;
    if (detected.items_db_path && !detected.items_db_path->empty()) {
        const auto cand = Utils::toUtf8Path(*detected.items_db_path);
        if (pathExists(cand)) {
            db_path = cand;
        }
    }
    if (db_path.empty()) {
        for (const auto& [dir, name] :
             {std::pair{folder_path, "items.otb"},
              std::pair{folder_path / "items", "items.otb"},
              std::pair{folder_path, "items.srv"},
              std::pair{folder_path / "items", "items.srv"}}) {
            if (auto found = Utils::findFileInDirIgnoreCase(dir, name);
                !found.empty()) {
                db_path = found;
                break;
            }
        }
    }
    if (db_path.empty() && profile) {
        const auto fallback_db = profile->getItemMetadataPath(
            std::nullopt, registry_snapshot.bundled_data_dir);
        if (!fallback_db.empty() && pathExists(fallback_db)) {
            db_path = fallback_db;
        }
    }
    if (db_path.empty() || !pathExists(db_path)) {
        result.error = "items.otb / items.srv not found in folder";
        spdlog::error("{}", result.error);
        return result;
    }
    if (cancelled()) {
        result.cancelled = true;
        result.error = "Secondary client loading cancelled";
        return result;
    }

    result.client_version = detected_version;
    spdlog::info("SecondaryClientData: Auto-detected version v{}", detected_version);

    const bool is_srv = Utils::equalsIgnoreCaseAscii(
        Utils::fromUtf8Path(db_path.extension()), ".srv");
    std::vector<IO::ServerItemFragment> server_items;
    if (is_srv) {
        auto srv_result = IO::SrvReader::read(db_path);
        if (cancelled()) {
            result.cancelled = true;
            result.error = "Secondary client loading cancelled";
            return result;
        }
        if (!srv_result.success) {
            result.error = "Failed to load SRV: " + srv_result.error;
            spdlog::error("{}", result.error);
            return result;
        }
        server_items = std::move(srv_result.items);
    } else {
        auto otb_result = IO::OtbReader::read(db_path);
        if (cancelled()) {
            result.cancelled = true;
            result.error = "Secondary client loading cancelled";
            return result;
        }
        if (!otb_result.success) {
            result.error = "Failed to load OTB: " + otb_result.error;
            spdlog::error("{}", result.error);
            return result;
        }
        server_items = std::move(otb_result.items);
    }

    const Domain::DatFormat dat_format =
        profile ? profile->getDatFormat() : Domain::DatFormat::Unknown;
    auto dat_reader = IO::DatReaderFactory::createForFormat(dat_format, detected_version);
    if (profile && dat_reader) {
        dat_reader->setFeatureOverrides(
            profile->getExtendedOverride(),
            profile->getFrameDurationsOverride(),
            profile->getFrameGroupsOverride());
    }
    auto dat_result = dat_reader->read(dat_path);
    if (cancelled()) {
        result.cancelled = true;
        result.error = "Secondary client loading cancelled";
        return result;
    }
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
        is_srv ? Domain::ItemDataSource::SRV : Domain::ItemDataSource::OTB,
        server_items, dat_result));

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
