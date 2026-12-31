#include "IO/MaterialIncludeResolver.h"

#include "IO/SidecarPathUtils.h"
#include "IO/XmlUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"

#include <format>
#include <pugixml.hpp>
#include <spdlog/spdlog.h>
#include <system_error>
#include <unordered_set>

namespace MapEditor::IO {
namespace {

void emitWarning(std::vector<std::string> *warnings, std::string msg) {
  spdlog::warn("[MaterialIncludeResolver] {}", msg);
  if (warnings) {
    warnings->push_back(std::move(msg));
  }
}

[[nodiscard]] pugi::xml_attribute findAttrIgnoreCase(const pugi::xml_node &node,
                                                     std::string_view name) {
  for (const pugi::xml_attribute attr : node.attributes()) {
    if (Utils::equalsIgnoreCaseAscii(attr.name(), name)) {
      return attr;
    }
  }
  return {};
}

} // namespace

bool isSafeMaterialIncludePath(std::string_view raw) noexcept {
  if (!isSafeSidecarPath(raw)) {
    return false;
  }
  bool has_meaningful_segment = false;
  size_t pos = 0;
  while (pos <= raw.size()) {
    size_t sep = pos;
    while (sep < raw.size() && !Detail::isPathSeparator(raw[sep])) {
      ++sep;
    }
    const std::string_view segment = raw.substr(pos, sep - pos);
    if (!segment.empty() && segment != ".") {
      has_meaningful_segment = true;
      break;
    }
    if (sep == raw.size()) {
      break;
    }
    pos = sep + 1;
  }
  return has_meaningful_segment;
}

void appendMaterialSectionIncludes(
    const pugi::xml_node &section_node,
    const std::filesystem::path &base_dir,
    std::string_view section_name,
    bool optional_folder,
    std::unordered_set<std::string> &seen_keys,
    std::vector<std::filesystem::path> &out_paths,
    std::vector<std::string> *warnings) {
  if (base_dir.empty()) {
    return;
  }

  const std::string base_key = Utils::pathComparisonKey(base_dir);
  auto tryAdd = [&](const std::filesystem::path &cand) {
    std::error_code file_ec;
    if (cand.empty() || !std::filesystem::is_regular_file(cand, file_ec) ||
        file_ec) {
      return;
    }
    const std::string key = Utils::pathComparisonKey(cand);
    if (seen_keys.insert(key).second) {
      out_paths.push_back(cand);
    } else {
      spdlog::debug(
          "[MaterialIncludeResolver] Skipping duplicate <{}> include '{}'",
          section_name, Utils::fromUtf8Path(cand));
    }
  };

  for (const pugi::xml_node inc : section_node.children()) {
    if (inc.type() != pugi::node_element ||
        !Utils::equalsIgnoreCaseAscii(inc.name(), "include")) {
      continue;
    }

    if (const auto file_attr = findAttrIgnoreCase(inc, "file")) {
      const std::string_view file_sv = file_attr.as_string();
      if (!file_sv.empty()) {
        if (!isSafeMaterialIncludePath(file_sv)) {
          emitWarning(warnings,
                      std::format("Ignored unsafe <{}> include file '{}'",
                                  section_name, file_sv));
          continue;
        }
        const std::filesystem::path target =
            base_dir / Utils::toUtf8Path(file_sv);
        std::error_code file_ec;
        if (!std::filesystem::is_regular_file(target, file_ec) || file_ec) {
          emitWarning(warnings,
                      std::format("Missing <{}> include file '{}'",
                                  section_name, Utils::fromUtf8Path(target)));
          continue;
        }
        tryAdd(target);
        continue;
      }
    }

    if (const auto folder_attr = findAttrIgnoreCase(inc, "folder")) {
      const std::string_view folder_sv = folder_attr.as_string();
      if (!folder_sv.empty()) {
        if (!isSafeMaterialIncludePath(folder_sv)) {
          emitWarning(warnings,
                      std::format("Ignored unsafe <{}> include folder '{}'",
                                  section_name, folder_sv));
          continue;
        }
        const std::filesystem::path folder_path =
            base_dir / Utils::toUtf8Path(folder_sv);
        if (Utils::pathComparisonKey(folder_path) == base_key) {
          emitWarning(
              warnings,
              std::format(
                  "Ignored <{}> include folder '{}' collapsing to manifest root",
                  section_name, folder_sv));
          continue;
        }
        std::error_code dir_ec;
        if (!std::filesystem::is_directory(folder_path, dir_ec) || dir_ec) {
          if (!optional_folder) {
            emitWarning(
                warnings,
                std::format("Missing <{}> include folder '{}'", section_name,
                            Utils::fromUtf8Path(folder_path)));
          } else {
            spdlog::debug(
                "[MaterialIncludeResolver] Optional <{}> folder not found: {}",
                section_name, Utils::fromUtf8Path(folder_path));
          }
          continue;
        }
        const bool recursive =
            findAttrIgnoreCase(inc, "subfolders").as_bool(false);
        for (const auto &xml_file :
             XmlUtils::collectXmlFiles(folder_path, recursive)) {
          tryAdd(xml_file);
        }
      }
    }
  }
}

std::optional<std::vector<std::filesystem::path>>
collectManifestSectionPaths(const std::filesystem::path &base_dir,
                            std::string_view section_name,
                            std::vector<std::string> *warnings) {
  if (base_dir.empty() || section_name.empty()) {
    return std::nullopt;
  }

  const std::filesystem::path manifest_path = base_dir / "materials.xml";
  std::error_code ec;
  if (!std::filesystem::is_regular_file(manifest_path, ec) || ec) {
    return std::nullopt;
  }

  pugi::xml_document doc;
  std::string err;
  const pugi::xml_node root =
      XmlUtils::loadXmlFile(manifest_path, "materials", doc, err);
  if (!root) {
    emitWarning(warnings,
                std::format("Failed to parse '{}': {}",
                            Utils::fromUtf8Path(manifest_path), err));
    return std::nullopt;
  }

  bool saw_section = false;
  std::vector<std::filesystem::path> out;
  std::unordered_set<std::string> seen;
  const bool optional_folder =
      Utils::equalsIgnoreCaseAscii(section_name, "tilesets") ||
      Utils::equalsIgnoreCaseAscii(section_name, "palettes");

  for (const pugi::xml_node child : root.children()) {
    if (child.type() != pugi::node_element ||
        !Utils::equalsIgnoreCaseAscii(child.name(), section_name)) {
      continue;
    }
    saw_section = true;
    appendMaterialSectionIncludes(child, base_dir, section_name,
                                  optional_folder, seen, out, warnings);
  }

  if (!saw_section) {
    return std::nullopt;
  }
  return out;
}

} // namespace MapEditor::IO
