#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Services/ClientAssetDetector.h"
#include "Services/ClientConfig/ClientConfigDraft.h"

namespace MapEditor::Services::ClientConfig {

/**
 * Stateless service responsible for client asset path/origin normalization,
 * readiness evaluation, and detection template matching.
 */
class ClientReadinessEvaluator {
public:
    ClientReadinessEvaluator() = default;

    // === Origin Initialization & Readiness Evaluation ===
    static void initDraftOrigins(ClientConfigDraft& draft,
                                 const std::filesystem::path& data_root);

    static void refreshDraftReadiness(ClientConfigDraft& draft,
                                      const std::filesystem::path& data_root);

    // Single source of truth for Startup/Load/Auto-match client validation.
    // Enforces configured paths, resolved custom items.xml, and full Protobuf
    // catalog-content.json validation (including doc.validate() checks).
    [[nodiscard]] static bool validateClientFilesForLoad(
        const Domain::ClientVersion& cv,
        const std::filesystem::path& data_root = {},
        std::string* out_error = nullptr);

    // === Template Matching & Runtime Change Detection ===
    [[nodiscard]] static const Domain::ClientTemplate* findBestTemplateForDetection(
        const DetailedAssetDetection& detailed,
        const std::filesystem::path& client_path,
        std::span<const Domain::ClientTemplate> templates);

    [[nodiscard]] static bool hasRuntimeRelevantChanges(const Domain::ClientVersion& a,
                                                        const Domain::ClientVersion& b);

    // === Asset Path & Origin Normalization ===
    [[nodiscard]] static std::optional<std::string> tryRelativeToBaseDir(
        const std::filesystem::path& child_path,
        const std::filesystem::path& base_dir);

    [[nodiscard]] static std::optional<std::string> tryRelativeToClientDir(
        const std::filesystem::path& file_path,
        const std::filesystem::path& client_dir);

    [[nodiscard]] static bool pathsEquivalent(const std::filesystem::path& a,
                                              const std::filesystem::path& b);

    [[nodiscard]] static std::string folderLeafName(const std::filesystem::path& folder);

    [[nodiscard]] static bool isAutoClientItemsDb(const std::filesystem::path& items_db_path,
                                                  const std::filesystem::path& client_dir);

    [[nodiscard]] static std::filesystem::path resolveBundledItemsDbPath(
        const Domain::ClientVersion& cv,
        const std::filesystem::path& data_root);

    [[nodiscard]] static std::filesystem::path resolveBundledItemsXmlPath(
        const Domain::ClientVersion& cv,
        const std::filesystem::path& data_root);

    [[nodiscard]] static std::filesystem::path findClientFolderItemsDb(
        const std::filesystem::path& client_dir,
        Domain::ItemDataSource ds);

    [[nodiscard]] static std::pair<std::string, AssetSourceOrigin> resolveAssetFileStorage(
        std::string_view file,
        const std::filesystem::path& client_dir,
        AssetSourceOrigin fallback_origin);

    [[nodiscard]] static std::pair<std::string, AssetSourceOrigin> normalizeDataDirectory(
        std::string_view dir,
        const std::filesystem::path& data_root);

    [[nodiscard]] static std::pair<std::filesystem::path, AssetSourceOrigin> normalizeItemsDbPath(
        const Domain::ClientVersion& cv,
        const std::filesystem::path& path,
        AssetSourceOrigin origin,
        const std::filesystem::path& data_root);

    [[nodiscard]] static std::pair<std::filesystem::path, AssetSourceOrigin> normalizeItemsXmlPath(
        const Domain::ClientVersion& cv,
        const std::filesystem::path& path,
        AssetSourceOrigin origin,
        const std::filesystem::path& data_root);

    // === Naming Helpers ===
    [[nodiscard]] static bool isPlaceholderClientName(std::string_view raw);
    [[nodiscard]] static std::string formatDefaultNameFromTemplate(
        const Domain::ClientTemplate& tpl);
};

} // namespace MapEditor::Services::ClientConfig
