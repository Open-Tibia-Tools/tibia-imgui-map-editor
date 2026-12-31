#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace pugi {
class xml_node;
}

namespace MapEditor::IO {

/**
 * Validate a relative file or folder reference from a materials.xml manifest.
 * Enforces all IO::isSafeSidecarPath checks and additionally rejects paths
 * that collapse to the manifest root directory itself (e.g. ".", "./", ".\").
 */
[[nodiscard]] bool isSafeMaterialIncludePath(std::string_view raw) noexcept;

/**
 * Resolve all `<include file="..." />` and `<include folder="..." subfolders="..." />`
 * entries under a single materials.xml section element (ASCII case-insensitive),
 * enforcing path safety, manifest-root collapse rejection, and section-scoped
 * deduplication via `Utils::pathComparisonKey`.
 */
void appendMaterialSectionIncludes(
    const pugi::xml_node &section_node,
    const std::filesystem::path &base_dir,
    std::string_view section_name,
    bool optional_folder,
    std::unordered_set<std::string> &seen_keys,
    std::vector<std::filesystem::path> &out_paths,
    std::vector<std::string> *warnings = nullptr);

/**
 * Resolve all XML file paths declared in `base_dir/materials.xml` under
 * `<section_name>` (ASCII case-insensitive).
 *
 * Returns:
 * - std::nullopt if `base_dir` is empty, `materials.xml` does not exist or
 *   cannot be parsed as <materials>, or no `<section_name>` element is present.
 * - A deduplicated list (via Utils::pathComparisonKey, scoped strictly to this
 *   section) of resolved XML files when at least one `<section_name>` exists.
 */
[[nodiscard]] std::optional<std::vector<std::filesystem::path>>
collectManifestSectionPaths(const std::filesystem::path &base_dir,
                            std::string_view section_name,
                            std::vector<std::string> *warnings = nullptr);

} // namespace MapEditor::IO
