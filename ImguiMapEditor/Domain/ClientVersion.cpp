#include "ClientVersion.h"
#include <algorithm>
#include <cctype>
namespace MapEditor {
namespace Domain {

namespace {

std::string toLowerCopy(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

bool isCatalogJsonSubpath(const std::string &file_or_path) {
    if (file_or_path.empty()) {
        return false;
    }
    const std::filesystem::path p(file_or_path);
    const std::string filename = toLowerCopy(p.filename().string());
    const std::string ext = toLowerCopy(p.extension().string());
    return filename == "catalog-content.json" || ext == ".json";
}

bool isAppearancesDatFilename(const std::filesystem::path &p) {
    const std::string lower = toLowerCopy(p.filename().string());
    return (lower.starts_with("appearances-") || lower == "appearances.dat") &&
           lower.ends_with(".dat");
}

} // namespace

ClientVersion::ClientVersion(uint32_t index, uint32_t version, const std::string &name,
                             uint32_t otb_version)
    : index_(index)
    , version_(version)
    , name_(name)
    , otb_version_(otb_version)
{
}

std::filesystem::path ClientVersion::getItemMetadataPath() const {
    // 1. User-provided path from preferences (explicit override)
    if (!custom_items_db_path_.empty()) {
        return custom_items_db_path_;
    }

    // 2. Default: data/[dataDirectory]/items.otb (or items.srv)
    auto data_dir = resolveDataPath();
    if (!data_dir.empty()) {
        switch (data_source_) {
        case ItemDataSource::SRV: {
            auto srv = data_dir / "items.srv";
            if (std::filesystem::exists(srv)) return srv;
            break;
        }
        case ItemDataSource::OTB: {
            auto otb = data_dir / "items.otb";
            if (std::filesystem::exists(otb)) return otb;
            break;
        }
        case ItemDataSource::DAT:
        case ItemDataSource::Protobuf:
        default:
            break;
        }
    }

    // 3. No fallback — client_path_ is not used for items.otb
    return {};
}

std::filesystem::path ClientVersion::resolveClientSubpath(const std::string &file_or_path) const {
    if (file_or_path.empty()) {
        return {};
    }
    std::filesystem::path p(file_or_path);
    if (p.is_absolute() || client_path_.empty()) {
        return p;
    }
    return client_path_ / p;
}

std::filesystem::path ClientVersion::getDatPath() const {
    return resolveClientSubpath(metadata_file_);
}

std::filesystem::path ClientVersion::getSprPath() const {
    return resolveClientSubpath(sprites_file_);
}

std::filesystem::path ClientVersion::getCatalogPath() const {
    if (isCatalogJsonSubpath(sprites_file_)) {
        return resolveClientSubpath(sprites_file_);
    }
    if (isCatalogJsonSubpath(metadata_file_)) {
        return resolveClientSubpath(metadata_file_);
    }
    std::error_code ec;
    if (!metadata_file_.empty()) {
        const auto dat = getDatPath();
        if (!dat.empty()) {
            const auto sibling = dat.parent_path() / "catalog-content.json";
            if (std::filesystem::exists(sibling, ec) &&
                !std::filesystem::is_directory(sibling, ec)) {
                return sibling;
            }
        }
    }
    if (!client_path_.empty()) {
        auto assets_catalog = client_path_ / "assets" / "catalog-content.json";
        if (std::filesystem::exists(assets_catalog, ec) &&
            !std::filesystem::is_directory(assets_catalog, ec)) {
            return assets_catalog;
        }
        auto root_catalog = client_path_ / "catalog-content.json";
        if (std::filesystem::exists(root_catalog, ec) &&
            !std::filesystem::is_directory(root_catalog, ec)) {
            return root_catalog;
        }
    }
    return {};
}

bool ClientVersion::hasValidPaths() const {
    std::error_code ec;
    if (data_source_ == ItemDataSource::Protobuf) {
        const auto catalog = getCatalogPath();
        return !catalog.empty() && std::filesystem::exists(catalog, ec);
    }
    const auto dat = getDatPath();
    return !dat.empty() && std::filesystem::exists(dat, ec);
}

bool ClientVersion::validateFiles() const {
    std::error_code ec;
    if (data_source_ == ItemDataSource::Protobuf) {
        const auto catalog = getCatalogPath();
        if (catalog.empty() || !isCatalogJsonSubpath(catalog.string()) ||
            !std::filesystem::exists(catalog, ec) ||
            std::filesystem::is_directory(catalog, ec)) {
            return false;
        }
        if (!sprites_file_.empty()) {
            const auto spr = getSprPath();
            if (spr.empty() || !std::filesystem::exists(spr, ec) ||
                std::filesystem::is_directory(spr, ec)) {
                return false;
            }
        }
        if (!metadata_file_.empty()) {
            const auto meta = getDatPath();
            if (!meta.empty() && toLowerCopy(meta.extension().string()) == ".dat" &&
                std::filesystem::exists(meta, ec) &&
                !std::filesystem::is_directory(meta, ec)) {
                return true;
            }
        }
        const auto dir = catalog.parent_path();
        if (dir.empty() || !std::filesystem::exists(dir, ec)) {
            return false;
        }
        for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec)) {
                continue;
            }
            if (isAppearancesDatFilename(entry.path())) {
                return true;
            }
        }
        return false;
    }

    const auto dat = getDatPath();
    const auto spr = getSprPath();
    if (dat.empty() || spr.empty() ||
        !std::filesystem::exists(dat, ec) || !std::filesystem::exists(spr, ec)) {
        return false;
    }

    switch (data_source_) {
    case ItemDataSource::OTB:
    case ItemDataSource::SRV: {
        auto path = getItemMetadataPath();
        if (!path.empty() && std::filesystem::exists(path, ec)) {
            return true;
        }
        auto filename = path.empty()
            ? ((data_source_ == ItemDataSource::SRV) ? "items.srv" : "items.otb")
            : path.filename().string();
        return std::filesystem::exists(std::filesystem::current_path() / "data" / filename, ec);
    }
    case ItemDataSource::DAT:
        return true;
    default:
        break;
    }

    return false;
}

void ClientVersion::backup() {
    backup_data_ = BackupData{
        version_,
        name_,
        otb_version_,
        otb_major_,
        map_versions_supported_,
        dat_signature_,
        spr_signature_,
        client_path_,
        data_directory_,
        description_,
        metadata_file_,
        sprites_file_,
        data_source_,
        is_default_,
        transparency_,
        extended_,
        frame_durations_,
        frame_groups_,
        dat_format_,
        custom_items_db_path_,
    };
}

void ClientVersion::restore() {
    version_ = backup_data_.version;
    name_ = backup_data_.name;
    otb_version_ = backup_data_.otb_version;
    otb_major_ = backup_data_.otb_major;
    map_versions_supported_ = backup_data_.map_versions_supported;
    dat_signature_ = backup_data_.dat_signature;
    spr_signature_ = backup_data_.spr_signature;
    client_path_ = backup_data_.client_path;
    data_directory_ = backup_data_.data_directory;
    description_ = backup_data_.description;
    metadata_file_ = backup_data_.metadata_file;
    sprites_file_ = backup_data_.sprites_file;
    data_source_ = backup_data_.data_source;
    is_default_ = backup_data_.is_default;
    transparency_ = backup_data_.transparency;
    extended_ = backup_data_.extended;
    frame_durations_ = backup_data_.frame_durations;
    frame_groups_ = backup_data_.frame_groups;
    dat_format_ = backup_data_.dat_format;
    custom_items_db_path_ = backup_data_.custom_items_db_path;
}

} // namespace Domain
} // namespace MapEditor
