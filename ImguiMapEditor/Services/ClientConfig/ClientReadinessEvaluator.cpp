#include "Services/ClientConfig/ClientReadinessEvaluator.h"

#include <array>
#include <cstddef>
#include <system_error>
#include <vector>

#include "IO/ItemXmlReader.h"
#include "IO/Protobuf/CatalogContentCodec.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"

namespace MapEditor::Services::ClientConfig {

namespace {

bool isRegularFile(const std::filesystem::path& p) {
    std::error_code ec;
    return !p.empty() && std::filesystem::is_regular_file(p, ec);
}

bool isDirectory(const std::filesystem::path& p) {
    std::error_code ec;
    return !p.empty() && std::filesystem::is_directory(p, ec);
}

std::string joinStrings(const std::vector<std::string>& items, std::string_view sep) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0u) out += sep;
        out += items[i];
    }
    return out;
}

AssetSourceOrigin resolveOrigin(AssetSourceOrigin draft_origin, bool found) noexcept {
    if (draft_origin != AssetSourceOrigin::None) return draft_origin;
    return found ? AssetSourceOrigin::ClientFolder : AssetSourceOrigin::None;
}

void evaluateDataDirReadiness(const ClientConfigDraft& draft,
                              const std::filesystem::path& data_root,
                              ClientReadinessInfo& info) {
    const auto& cv = draft.client;
    const auto resolved_data_dir = cv.resolveDataPath(data_root);
    info.has_data_dir = !resolved_data_dir.empty() && isDirectory(resolved_data_dir);
    if (info.has_data_dir) {
        info.resolved_data_dir_path = formatNativePath(resolved_data_dir);
    } else if (!cv.getDataDirectory().empty()) {
        const std::filesystem::path raw = Utils::toUtf8Path(cv.getDataDirectory());
        info.resolved_data_dir_path = raw.is_absolute()
            ? formatNativePath(raw)
            : (!data_root.empty() ? formatNativePath(data_root / raw) : cv.getDataDirectory());
    }
    if (!cv.getDataDirectory().empty()) {
        const std::filesystem::path raw = Utils::toUtf8Path(cv.getDataDirectory());
        const bool is_bundled =
            raw.is_relative() ||
            ClientReadinessEvaluator::tryRelativeToBaseDir(raw, data_root).has_value();
        info.data_dir_origin = is_bundled
            ? AssetSourceOrigin::BundledData
            : AssetSourceOrigin::UserOverride;
    } else {
        info.data_dir_origin = draft.data_dir_origin;
    }
}

void evaluateProtobufAssetsReadiness(const ClientConfigDraft& draft,
                                     ClientReadinessInfo& info) {
    const auto& cv = draft.client;
    const auto catalog = IO::CatalogContentCodec::findCatalogPath(cv);
    const bool catalog_exists = isRegularFile(catalog);
    std::string proto_err;
    bool doc_valid = false;
    if (catalog_exists) {
        IO::CatalogContentDocument doc;
        std::vector<std::string> warnings;
        doc_valid =
            IO::CatalogContentCodec::loadFromFile(catalog, doc, proto_err) &&
            doc.validate(warnings, proto_err);
    }

    info.has_sprites = catalog_exists && doc_valid;
    info.resolved_sprites_path = catalog_exists
        ? formatNativePath(catalog)
        : (!cv.getSpritesFile().empty() ? formatNativePath(cv.getSprPath()) : std::string{});
    info.sprites_origin = resolveOrigin(draft.sprites_origin, catalog_exists);

    info.has_items_db = true;
    info.items_db_hint = "Not used for DAT / Protobuf";
    if (!catalog_exists) {
        info.has_metadata = false;
        info.resolved_metadata_path =
            !cv.getMetadataFile().empty() ? formatNativePath(cv.getDatPath()) : std::string{};
        info.metadata_origin = resolveOrigin(draft.metadata_origin, false);
        info.missing_files.push_back("catalog-content.json");
        info.missing_files.push_back("appearances-*.dat");
        return;
    }

    if (!doc_valid) {
        info.has_metadata = false;
        info.resolved_metadata_path =
            !cv.getMetadataFile().empty() ? formatNativePath(cv.getDatPath()) : std::string{};
        info.metadata_origin = resolveOrigin(draft.metadata_origin, false);
        info.missing_files.push_back("catalog-content.json (invalid)");
        return;
    }

    const auto appearances = IO::CatalogContentCodec::resolveAppearancesPath(cv);
    info.has_metadata = isRegularFile(appearances);
    info.resolved_metadata_path = info.has_metadata
        ? formatNativePath(appearances)
        : (!cv.getMetadataFile().empty() ? formatNativePath(cv.getDatPath()) : std::string{});
    info.metadata_origin = resolveOrigin(draft.metadata_origin, info.has_metadata);
    if (!info.has_metadata) {
        info.missing_files.push_back("appearances-*.dat");
    }
}

void evaluateLegacyItemsDbReadiness(const ClientConfigDraft& draft,
                                    const std::filesystem::path& data_root,
                                    ClientReadinessInfo& info) {
    const auto& cv = draft.client;
    if (cv.getDataSource() != Domain::ItemDataSource::OTB &&
        cv.getDataSource() != Domain::ItemDataSource::SRV) {
        info.has_items_db = true;
        info.items_db_hint = "Not used for DAT / Protobuf";
        return;
    }

    const char* expected =
        (cv.getDataSource() == Domain::ItemDataSource::SRV) ? "items.srv" : "items.otb";
    if (!cv.getCustomItemsDbPath().empty()) {
        auto db_path = cv.getCustomItemsDbPath();
        if (db_path.is_relative() && !cv.getClientPath().empty()) {
            db_path = cv.getClientPath() / db_path;
        }
        info.has_items_db = isRegularFile(db_path);
        info.resolved_items_db_path = formatNativePath(db_path);
        const bool is_client_auto =
            draft.items_db_origin == AssetSourceOrigin::ClientFolder ||
            ClientReadinessEvaluator::isAutoClientItemsDb(db_path, cv.getClientPath());
        info.items_db_origin = is_client_auto
            ? AssetSourceOrigin::ClientFolder
            : AssetSourceOrigin::UserOverride;
        if (!info.has_items_db) info.missing_files.push_back(expected);
    } else {
        auto db_path = cv.getItemMetadataPath(std::nullopt, data_root);
        if (!isRegularFile(db_path) && !data_root.empty() && isRegularFile(data_root / expected)) {
            db_path = data_root / expected;
        }
        info.has_items_db = isRegularFile(db_path);
        if (info.has_items_db) {
            info.resolved_items_db_path = formatNativePath(db_path);
            info.items_db_origin =
                ClientReadinessEvaluator::isAutoClientItemsDb(db_path, cv.getClientPath())
                    ? AssetSourceOrigin::ClientFolder
                    : AssetSourceOrigin::BundledData;
        } else {
            info.missing_files.push_back(expected);
        }
    }
    info.items_db_hint = "Bundled (from Data Directory)";
}

void evaluateLegacyAssetsReadiness(const ClientConfigDraft& draft,
                                   const std::filesystem::path& data_root,
                                   ClientReadinessInfo& info) {
    const auto& cv = draft.client;
    const auto dat = cv.getResolvedDatPath();
    const auto spr = cv.getResolvedSprPath();

    info.has_metadata = isRegularFile(dat);
    info.resolved_metadata_path = info.has_metadata
        ? formatNativePath(dat)
        : (!cv.getMetadataFile().empty() ? formatNativePath(cv.getDatPath()) : std::string{});
    info.metadata_origin = resolveOrigin(draft.metadata_origin, info.has_metadata);

    info.has_sprites = isRegularFile(spr);
    info.resolved_sprites_path = info.has_sprites
        ? formatNativePath(spr)
        : (!cv.getSpritesFile().empty() ? formatNativePath(cv.getSprPath()) : std::string{});
    info.sprites_origin = resolveOrigin(draft.sprites_origin, info.has_sprites);

    if (!info.has_metadata) info.missing_files.push_back("Metadata (.dat)");
    if (!info.has_sprites) info.missing_files.push_back("Sprites (.spr)");

    evaluateLegacyItemsDbReadiness(draft, data_root, info);
}

void evaluateItemsXmlReadiness(const Domain::ClientVersion& cv,
                               const std::filesystem::path& data_root,
                               ClientReadinessInfo& info) {
    info.items_xml_hint = "Bundled (from Data Directory)";
    if (!cv.getCustomItemsXmlPath().empty()) {
        const auto xml_path = normalizeNativePath(cv.getCustomItemsXmlPath());
        info.has_items_xml = isRegularFile(xml_path);
        info.resolved_items_xml_path = Utils::fromUtf8Path(xml_path);
        info.items_xml_origin = AssetSourceOrigin::UserOverride;
    } else if (const auto bundled_xml =
                   ClientReadinessEvaluator::resolveBundledItemsXmlPath(cv, data_root);
               !bundled_xml.empty()) {
        info.has_items_xml = true;
        info.resolved_items_xml_path = Utils::fromUtf8Path(bundled_xml);
        info.items_xml_origin = AssetSourceOrigin::BundledData;
    }
}

} // namespace

bool ClientReadinessEvaluator::validateClientFilesForLoad(
    const Domain::ClientVersion& cv,
    const std::filesystem::path& data_root,
    std::string* out_error) {
    if (!cv.isConfigured()) {
        if (out_error) {
            *out_error = "Client path is not configured.";
        }
        return false;
    }
    if (!cv.getCustomItemsXmlPath().empty()) {
        const auto xml_path = cv.getResolvedCustomItemsXmlPath();
        if (!isRegularFile(xml_path)) {
            if (out_error) {
                *out_error = "Configured custom items.xml does not exist: " +
                             Utils::fromUtf8Path(xml_path);
            }
            return false;
        }
    }
    if (cv.getDataSource() == Domain::ItemDataSource::Protobuf) {
        if (!cv.getSpritesFile().empty() && !isRegularFile(cv.getSprPath())) {
            if (out_error) {
                *out_error = "Configured sprites file does not exist: " +
                             Utils::fromUtf8Path(cv.getSprPath());
            }
            return false;
        }
        return IO::CatalogContentCodec::validateClientProtobufFiles(cv, out_error);
    }
    if (!cv.validateFiles(data_root)) {
        if (out_error) {
            *out_error = "Required client files are missing.";
        }
        return false;
    }
    return true;
}

void ClientReadinessEvaluator::initDraftOrigins(ClientConfigDraft& draft,
                                                const std::filesystem::path& data_root) {
    const auto& cv = draft.client;
    draft.metadata_origin = AssetSourceOrigin::None;
    draft.sprites_origin = AssetSourceOrigin::None;
    draft.items_db_origin = AssetSourceOrigin::None;
    draft.items_xml_origin = AssetSourceOrigin::None;
    draft.data_dir_origin = AssetSourceOrigin::None;

    if (!cv.getMetadataFile().empty()) {
        const std::filesystem::path p = Utils::toUtf8Path(cv.getMetadataFile());
        draft.metadata_origin =
            (p.is_absolute() && !tryRelativeToClientDir(p, cv.getClientPath()).has_value())
                ? AssetSourceOrigin::UserOverride
                : AssetSourceOrigin::ClientFolder;
    }
    if (!cv.getSpritesFile().empty()) {
        const std::filesystem::path p = Utils::toUtf8Path(cv.getSpritesFile());
        draft.sprites_origin =
            (p.is_absolute() && !tryRelativeToClientDir(p, cv.getClientPath()).has_value())
                ? AssetSourceOrigin::UserOverride
                : AssetSourceOrigin::ClientFolder;
    }
    if (!cv.getCustomItemsDbPath().empty()) {
        draft.items_db_origin = isAutoClientItemsDb(cv.getCustomItemsDbPath(), cv.getClientPath())
            ? AssetSourceOrigin::ClientFolder
            : AssetSourceOrigin::UserOverride;
    }
    if (!cv.getCustomItemsXmlPath().empty()) {
        draft.items_xml_origin = AssetSourceOrigin::UserOverride;
    }
    if (!cv.getDataDirectory().empty()) {
        const std::filesystem::path p = Utils::toUtf8Path(cv.getDataDirectory());
        const bool is_bundled =
            p.is_relative() || tryRelativeToBaseDir(p, data_root).has_value();
        draft.data_dir_origin = is_bundled
            ? AssetSourceOrigin::BundledData
            : AssetSourceOrigin::UserOverride;
    }
}

void ClientReadinessEvaluator::refreshDraftReadiness(ClientConfigDraft& draft,
                                                     const std::filesystem::path& data_root) {
    ClientReadinessInfo info;
    const auto& cv = draft.client;
    const bool is_proto = (cv.getDataSource() == Domain::ItemDataSource::Protobuf);

    info.has_client_folder = !cv.getClientPath().empty() && isDirectory(cv.getClientPath());
    evaluateDataDirReadiness(draft, data_root, info);

    if (is_proto) {
        evaluateProtobufAssetsReadiness(draft, info);
    } else {
        evaluateLegacyAssetsReadiness(draft, data_root, info);
    }

    evaluateItemsXmlReadiness(cv, data_root, info);

    if (cv.getVersion() == 0u || (!cv.isConfigured() && cv.getClientPath().empty())) {
        info.status = ClientReadinessStatus::NeedsSetup;
        info.summary =
            "Select a Client Folder to auto-detect files, or pick a Client Version template below.";
    } else if (validateClientFilesForLoad(cv, data_root)) {
        info.status = ClientReadinessStatus::Ready;
        info.summary = "Ready - all required client files verified.";
    } else {
        info.status = ClientReadinessStatus::MissingFiles;
        if (!cv.getClientPath().empty() && !info.has_client_folder && info.missing_files.empty()) {
            info.missing_files.push_back("Client folder");
        }
        info.summary = info.missing_files.empty()
            ? "Required client files are missing."
            : "Missing: " + joinStrings(info.missing_files, ", ");
    }

    draft.readiness = std::move(info);
}

const Domain::ClientTemplate* ClientReadinessEvaluator::findBestTemplateForDetection(
    const DetailedAssetDetection& detailed,
    const std::filesystem::path& client_path,
    std::span<const Domain::ClientTemplate> templates) {
    if (templates.empty()) return nullptr;

    if (detailed.detected_source == Domain::ItemDataSource::Protobuf) {
        const std::string lower_leaf = Utils::toLowerAscii(folderLeafName(client_path));
        const Domain::ClientTemplate* latest_proto = nullptr;
        for (const auto& tpl : templates) {
            if (tpl.data_source != Domain::ItemDataSource::Protobuf || tpl.otbm_versions.empty()) {
                continue;
            }
            if (!lower_leaf.empty()) {
                const std::string ver_dot = formatClientVersionNumber(tpl.version);
                const std::string ver_num = std::to_string(tpl.version);
                if (lower_leaf.find(ver_dot) != std::string::npos ||
                    lower_leaf.find(ver_num) != std::string::npos) {
                    return &tpl;
                }
            }
            if (!latest_proto || tpl.version >= latest_proto->version) {
                latest_proto = &tpl;
            }
        }
        return latest_proto;
    }

    if (detailed.matched_template_name.has_value()) {
        for (const auto& tpl : templates) {
            if (tpl.name == *detailed.matched_template_name &&
                (!detailed.matched_version || tpl.version == *detailed.matched_version)) {
                return &tpl;
            }
        }
    }
    if (detailed.matched_version.has_value()) {
        const Domain::ClientTemplate* fallback = nullptr;
        for (const auto& tpl : templates) {
            if (tpl.version != *detailed.matched_version) continue;
            if (detailed.matched_source && tpl.data_source == *detailed.matched_source) {
                return &tpl;
            }
            if (!fallback) fallback = &tpl;
        }
        return fallback;
    }
    return nullptr;
}

bool ClientReadinessEvaluator::hasRuntimeRelevantChanges(const Domain::ClientVersion& a,
                                                         const Domain::ClientVersion& b) {
    return a.getVersion() != b.getVersion() ||
           a.getClientPath() != b.getClientPath() ||
           a.getDataDirectory() != b.getDataDirectory() ||
           a.getMetadataFile() != b.getMetadataFile() ||
           a.getSpritesFile() != b.getSpritesFile() ||
           a.getCustomItemsDbPath() != b.getCustomItemsDbPath() ||
           a.getCustomItemsXmlPath() != b.getCustomItemsXmlPath() ||
           a.getDataSource() != b.getDataSource() ||
           a.getDatFormat() != b.getDatFormat() ||
           a.isTransparent() != b.isTransparent() ||
           a.supportsExtendedSprites() != b.supportsExtendedSprites() ||
           a.supportsFrameDurations() != b.supportsFrameDurations() ||
           a.supportsFrameGroups() != b.supportsFrameGroups();
}

std::optional<std::string> ClientReadinessEvaluator::tryRelativeToBaseDir(
    const std::filesystem::path& child_path,
    const std::filesystem::path& base_dir) {
    if (child_path.empty() || base_dir.empty()) return std::nullopt;
    if (child_path.is_relative()) {
        const std::string gen = Utils::toGenericUtf8Path(normalizeNativePath(child_path));
        if (gen.empty() || gen == "." || gen.starts_with("..")) return std::nullopt;
        return gen;
    }

    std::error_code ec;
    const auto norm_child = normalizeNativePath(child_path);
    auto norm_base = normalizeNativePath(base_dir);
    if (norm_base.is_relative()) {
        const auto abs_base = std::filesystem::absolute(norm_base, ec);
        if (!ec && !abs_base.empty()) {
            norm_base = normalizeNativePath(abs_base);
        }
        ec.clear();
    }

    std::filesystem::path rel = std::filesystem::relative(norm_child, norm_base, ec);
    if (ec || rel.empty()) {
        rel = norm_child.lexically_relative(norm_base);
    }
    std::string gen = Utils::toGenericUtf8Path(rel);
    if (!gen.empty() && gen != "." && !gen.starts_with("..")) {
        return gen;
    }

#ifdef _WIN32
    const std::string base_key = Utils::pathComparisonKey(norm_base);
    if (!base_key.empty()) {
        std::vector<std::filesystem::path> segments;
        std::filesystem::path cur = norm_child;
        while (!cur.empty()) {
            if (Utils::pathComparisonKey(cur) == base_key) {
                if (segments.empty()) {
                    return std::nullopt;
                }
                std::filesystem::path assembled;
                for (auto it = segments.rbegin(); it != segments.rend(); ++it) {
                    assembled /= *it;
                }
                const std::string sub = Utils::toGenericUtf8Path(assembled);
                if (!sub.empty() && sub != "." && !sub.starts_with("..")) {
                    return sub;
                }
                return std::nullopt;
            }
            const auto parent = cur.parent_path();
            if (parent == cur) {
                break;
            }
            segments.push_back(cur.filename());
            cur = parent;
        }
    }
#endif
    return std::nullopt;
}

std::optional<std::string> ClientReadinessEvaluator::tryRelativeToClientDir(
    const std::filesystem::path& file_path,
    const std::filesystem::path& client_dir) {
    return tryRelativeToBaseDir(file_path, client_dir);
}

bool ClientReadinessEvaluator::pathsEquivalent(const std::filesystem::path& a,
                                               const std::filesystem::path& b) {
    return Utils::equalsPathIgnoreCase(a, b);
}

std::string ClientReadinessEvaluator::folderLeafName(const std::filesystem::path& folder) {
    if (folder.empty()) return {};
    std::string leaf = Utils::fromUtf8Path(folder.filename());
    if (leaf.empty() && folder.has_parent_path()) {
        leaf = Utils::fromUtf8Path(folder.parent_path().filename());
    }
    return leaf;
}

bool ClientReadinessEvaluator::isAutoClientItemsDb(const std::filesystem::path& items_db_path,
                                                   const std::filesystem::path& client_dir) {
    const auto rel = tryRelativeToClientDir(items_db_path, client_dir);
    if (!rel.has_value()) return false;
    std::string low = Utils::toLowerAscii(*rel);
    for (char& ch : low) {
        if (ch == '\\') ch = '/';
    }
    return low == "items.otb" || low == "items.srv" ||
           low == "items/items.otb" || low == "items/items.srv";
}

std::filesystem::path ClientReadinessEvaluator::resolveBundledItemsDbPath(
    const Domain::ClientVersion& cv,
    const std::filesystem::path& data_root) {
    if (cv.getDataSource() != Domain::ItemDataSource::OTB &&
        cv.getDataSource() != Domain::ItemDataSource::SRV) {
        return {};
    }
    const char* expected =
        (cv.getDataSource() == Domain::ItemDataSource::SRV) ? "items.srv" : "items.otb";
    const auto resolved_dir = cv.resolveDataPath(data_root);
    if (!resolved_dir.empty() && isRegularFile(resolved_dir / expected)) {
        return normalizeNativePath(resolved_dir / expected);
    }
    if (!data_root.empty() && isRegularFile(data_root / expected)) {
        return normalizeNativePath(data_root / expected);
    }
    return {};
}

std::filesystem::path ClientReadinessEvaluator::resolveBundledItemsXmlPath(
    const Domain::ClientVersion& cv,
    const std::filesystem::path& data_root) {
    const auto resolved_dir = cv.resolveDataPath(data_root);
    if (resolved_dir.empty()) return {};
    const auto candidates = IO::ItemXmlReader::collectCandidatePaths(resolved_dir);
    if (candidates.empty()) return {};
    return normalizeNativePath(candidates.front());
}

std::filesystem::path ClientReadinessEvaluator::findClientFolderItemsDb(
    const std::filesystem::path& client_dir,
    Domain::ItemDataSource ds) {
    if (client_dir.empty() || ds == Domain::ItemDataSource::DAT ||
        ds == Domain::ItemDataSource::Protobuf) {
        return {};
    }
    const bool prefer_srv = (ds == Domain::ItemDataSource::SRV);
    const std::array<const char*, 4> cands = {
        prefer_srv ? "items.srv" : "items.otb",
        prefer_srv ? "items.otb" : "items.srv",
        prefer_srv ? "items/items.srv" : "items/items.otb",
        prefer_srv ? "items/items.otb" : "items/items.srv",
    };
    for (const char* name : cands) {
        const std::filesystem::path rel = Utils::toUtf8Path(name);
        const auto p = Utils::findFileInDirIgnoreCase(
            client_dir / rel.parent_path(), Utils::fromUtf8Path(rel.filename()));
        if (!p.empty()) {
            return normalizeNativePath(p);
        }
    }
    return {};
}

std::pair<std::string, AssetSourceOrigin> ClientReadinessEvaluator::resolveAssetFileStorage(
    std::string_view file,
    const std::filesystem::path& client_dir,
    AssetSourceOrigin fallback_origin) {
    if (file.empty()) return {{}, AssetSourceOrigin::None};
    const std::filesystem::path p = Utils::toUtf8Path(file);
    if (auto rel = tryRelativeToClientDir(p, client_dir); rel.has_value()) {
        return {*rel, AssetSourceOrigin::ClientFolder};
    }
    return {p.is_absolute() ? formatNativePath(p) : std::string(file),
            p.is_absolute() ? AssetSourceOrigin::UserOverride : fallback_origin};
}

std::pair<std::string, AssetSourceOrigin> ClientReadinessEvaluator::normalizeDataDirectory(
    std::string_view dir,
    const std::filesystem::path& data_root) {
    if (dir.empty()) {
        return {{}, AssetSourceOrigin::None};
    }
    const auto p = normalizeNativePath(Utils::toUtf8Path(dir));
    if (auto rel = tryRelativeToBaseDir(p, data_root); rel.has_value()) {
        return {*rel, AssetSourceOrigin::BundledData};
    }
    if (!p.is_absolute()) {
        return {Utils::toGenericUtf8Path(p), AssetSourceOrigin::BundledData};
    }
    std::string formatted = Utils::fromUtf8Path(p);
    const bool still_absolute = Utils::toUtf8Path(formatted).is_absolute();
    return {std::move(formatted),
            still_absolute ? AssetSourceOrigin::UserOverride : AssetSourceOrigin::BundledData};
}

std::pair<std::filesystem::path, AssetSourceOrigin> ClientReadinessEvaluator::normalizeItemsDbPath(
    const Domain::ClientVersion& cv,
    const std::filesystem::path& path,
    AssetSourceOrigin origin,
    const std::filesystem::path& data_root) {
    if (path.empty()) {
        return {{}, AssetSourceOrigin::None};
    }
    const auto norm = normalizeNativePath(path);
    const auto bundled = resolveBundledItemsDbPath(cv, data_root);
    if (!bundled.empty() && pathsEquivalent(norm, bundled)) {
        return {{}, AssetSourceOrigin::None};
    }
    if (isAutoClientItemsDb(norm, cv.getClientPath())) {
        const auto full = (norm.is_relative() && !cv.getClientPath().empty())
            ? normalizeNativePath(cv.getClientPath() / norm)
            : norm;
        return {full, AssetSourceOrigin::ClientFolder};
    }
    return {norm, origin};
}

std::pair<std::filesystem::path, AssetSourceOrigin> ClientReadinessEvaluator::normalizeItemsXmlPath(
    const Domain::ClientVersion& cv,
    const std::filesystem::path& path,
    AssetSourceOrigin origin,
    const std::filesystem::path& data_root) {
    if (path.empty()) {
        return {{}, AssetSourceOrigin::None};
    }
    const auto norm = normalizeNativePath(path);
    const auto bundled = resolveBundledItemsXmlPath(cv, data_root);
    if (!bundled.empty() && pathsEquivalent(norm, bundled)) {
        return {{}, AssetSourceOrigin::None};
    }
    return {norm, origin};
}

bool ClientReadinessEvaluator::isPlaceholderClientName(std::string_view raw) {
    raw = Utils::trimAsciiWhitespace(raw);
    return raw.empty() || raw.starts_with("New Client");
}

std::string ClientReadinessEvaluator::formatDefaultNameFromTemplate(
    const Domain::ClientTemplate& tpl) {
    if (!tpl.name.empty()) {
        if (tpl.name.front() >= '0' && tpl.name.front() <= '9') {
            return "Tibia " + tpl.name;
        }
        return tpl.name;
    }
    if (tpl.version > 0u) {
        return "Tibia " + formatClientVersionNumber(tpl.version);
    }
    return "Tibia Client";
}

} // namespace MapEditor::Services::ClientConfig
