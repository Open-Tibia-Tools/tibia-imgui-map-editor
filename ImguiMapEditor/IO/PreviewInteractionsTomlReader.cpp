#include "IO/PreviewInteractionsTomlReader.h"

#include "Utils/PathUtf8.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <fstream>
#include <limits>
#include <span>
#include <sstream>
#include <toml++/toml.hpp>

namespace MapEditor::IO {
namespace {

void warnUnknownKeys(const toml::table& tbl, std::string_view section,
                     std::span<const std::string_view> allowed,
                     std::vector<std::string>& warnings) {
    for (const auto& [k, _] : tbl) {
        const std::string_view key_sv = k.str();
        if (std::ranges::find(allowed, key_sv) == allowed.end()) {
            if (section.empty()) {
                warnings.push_back(std::format("Unknown top-level key/section '{}'.", key_sv));
            } else {
                warnings.push_back(std::format("Unknown key '{}.{}'.", section, key_sv));
            }
        }
    }
}

const toml::table* readSectionTable(const toml::table& root, std::string_view section,
                                    std::vector<std::string>& warnings) {
    const auto* node = root.get(section);
    if (!node) return nullptr;
    const auto* tbl = node->as_table();
    if (!tbl) {
        warnings.push_back(std::format("Section '[{}]' is not a table.", section));
        return nullptr;
    }
    return tbl;
}

void readBool(const toml::table& tbl, std::string_view section, std::string_view key,
              bool& dst, std::vector<std::string>& warnings) {
    const auto* node = tbl.get(key);
    if (!node) return;
    if (const auto val = node->value<bool>()) {
        dst = *val;
    } else {
        warnings.push_back(std::format("Key '{}.{}' must be a boolean.", section, key));
    }
}

void readU16List(const toml::table& tbl, std::string_view section, std::string_view key,
                 std::vector<uint16_t>& dst, std::vector<std::string>& warnings) {
    const auto* node = tbl.get(key);
    if (!node) return;
    const auto* arr = node->as_array();
    if (!arr) {
        warnings.push_back(std::format("Key '{}.{}' is not an array of IDs.", section, key));
        return;
    }
    dst.clear();
    dst.reserve(arr->size());
    for (size_t i = 0; i < arr->size(); ++i) {
        const auto val = (*arr)[i].value<int64_t>();
        if (val && *val > 0 && *val <= std::numeric_limits<uint16_t>::max()) {
            dst.push_back(static_cast<uint16_t>(*val));
        } else {
            warnings.push_back(std::format(
                "Ignoring invalid ID at '{}.{}'[{}] (expected 1..65535).", section, key, i));
        }
    }
}

void readPairList(const toml::table& tbl, std::string_view section, std::string_view key,
                  std::vector<Domain::PreviewIdPair>& dst, std::vector<std::string>& warnings) {
    const auto* node = tbl.get(key);
    if (!node) return;
    const auto* arr = node->as_array();
    if (!arr) {
        warnings.push_back(
            std::format("Key '{}.{}' is not an array of [from, to] pairs.", section, key));
        return;
    }
    dst.clear();
    dst.reserve(arr->size());
    for (size_t i = 0; i < arr->size(); ++i) {
        const auto* pair_arr = (*arr)[i].as_array();
        if (!pair_arr || pair_arr->size() != 2) {
            warnings.push_back(std::format(
                "Ignoring malformed pair at '{}.{}'[{}] (expected [from, to]).", section, key, i));
            continue;
        }
        const auto a = (*pair_arr)[0].value<int64_t>();
        const auto b = (*pair_arr)[1].value<int64_t>();
        constexpr int64_t kMaxId = std::numeric_limits<uint16_t>::max();
        if (a && b && *a > 0 && *a <= kMaxId && *b > 0 && *b <= kMaxId && *a != *b) {
            dst.push_back({static_cast<uint16_t>(*a), static_cast<uint16_t>(*b)});
        } else {
            warnings.push_back(
                std::format("Ignoring out-of-range or identical pair at '{}.{}'[{}].",
                            section, key, i));
        }
    }
}

void parseAttributes(const toml::table& root, Domain::PreviewAttributeRules& out,
                     std::vector<std::string>& warnings) {
    const auto* tbl = readSectionTable(root, "attributes", warnings);
    if (!tbl) return;
    static constexpr std::array<std::string_view, 2> kKeys = {
        "auto_detect_doors", "auto_detect_decay_holes"
    };
    warnUnknownKeys(*tbl, "attributes", kKeys, warnings);
    readBool(*tbl, "attributes", "auto_detect_doors", out.auto_detect_doors, warnings);
    readBool(*tbl, "attributes", "auto_detect_decay_holes", out.auto_detect_decay_holes, warnings);
}

void parseSnowAndSwimming(const toml::table& root,
                          Domain::PreviewSnowFootprintRules& snow,
                          Domain::PreviewSwimmingRules& swim,
                          std::vector<std::string>& warnings) {
    if (const auto* tbl = readSectionTable(root, "snow_footprints", warnings)) {
        static constexpr std::array<std::string_view, 2> kKeys = {
            "enabled", "default_duration_ms"
        };
        warnUnknownKeys(*tbl, "snow_footprints", kKeys, warnings);
        readBool(*tbl, "snow_footprints", "enabled", snow.enabled, warnings);
        if (const auto* node = tbl->get("default_duration_ms")) {
            const auto v = node->value<int64_t>();
            if (!v || *v <= 0) {
                warnings.push_back(
                    "Key 'snow_footprints.default_duration_ms' must be a positive integer.");
            } else if (*v < Domain::PreviewSnowFootprintRules::kMinDurationMs) {
                warnings.push_back(std::format(
                    "Key 'snow_footprints.default_duration_ms' ({}) clamped to minimum {} ms.",
                    *v, Domain::PreviewSnowFootprintRules::kMinDurationMs));
                snow.default_duration_ms = Domain::PreviewSnowFootprintRules::kMinDurationMs;
            } else {
                snow.default_duration_ms = *v;
            }
        }
    }
    if (const auto* tbl = readSectionTable(root, "swimming", warnings)) {
        static constexpr std::array<std::string_view, 2> kKeys = {
            "enabled", "swim_look_type"
        };
        warnUnknownKeys(*tbl, "swimming", kKeys, warnings);
        readBool(*tbl, "swimming", "enabled", swim.enabled, warnings);
        if (const auto* node = tbl->get("swim_look_type")) {
            const auto v = node->value<int64_t>();
            if (v && *v > 0 && *v <= std::numeric_limits<uint16_t>::max()) {
                swim.swim_look_type = static_cast<uint16_t>(*v);
            } else {
                warnings.push_back(
                    "Key 'swimming.swim_look_type' must be an integer in 1..65535 "
                    "(use swimming.enabled = false to disable).");
            }
        }
    }
}

void parseIdRuleSet(const toml::table& root, std::string_view section,
                    Domain::PreviewIdRuleSet& out, std::vector<std::string>& warnings) {
    const auto* tbl = readSectionTable(root, section, warnings);
    if (!tbl) return;
    static constexpr std::array<std::string_view, 11> kKeys = {
        "up_ladders", "down_uses", "rope_spots", "static_door_ids", "swim_grounds",
        "hole_pairs", "window_pairs", "light_pairs", "lever_pairs",
        "pressure_switch_pairs", "snow_footprint_pairs"
    };
    warnUnknownKeys(*tbl, section, kKeys, warnings);
    readU16List(*tbl, section, "up_ladders", out.up_ladders, warnings);
    readU16List(*tbl, section, "down_uses", out.down_uses, warnings);
    readU16List(*tbl, section, "rope_spots", out.rope_spots, warnings);
    readU16List(*tbl, section, "static_door_ids", out.static_door_ids, warnings);
    readU16List(*tbl, section, "swim_grounds", out.swim_grounds, warnings);
    readPairList(*tbl, section, "hole_pairs", out.hole_pairs, warnings);
    readPairList(*tbl, section, "window_pairs", out.window_pairs, warnings);
    readPairList(*tbl, section, "light_pairs", out.light_pairs, warnings);
    readPairList(*tbl, section, "lever_pairs", out.lever_pairs, warnings);
    readPairList(*tbl, section, "pressure_switch_pairs", out.pressure_switch_pairs, warnings);
    readPairList(*tbl, section, "snow_footprint_pairs", out.snow_footprint_pairs, warnings);
}

} // namespace

PreviewInteractionsLoadResult PreviewInteractionsTomlReader::loadFromFile(
    const std::filesystem::path& path,
    Domain::PreviewInteractionConfig base_config) {
    const std::string path_utf8 = Utils::fromUtf8Path(path);
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return {.success = false,
                .config = std::move(base_config),
                .error = std::format("Failed to open '{}'.", path_utf8)};
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    if (!file.good() && !file.eof()) {
        return {.success = false,
                .config = std::move(base_config),
                .error = std::format("Failed to read '{}'.", path_utf8)};
    }
    return loadFromString(buffer.str(), path_utf8, std::move(base_config));
}

PreviewInteractionsLoadResult PreviewInteractionsTomlReader::loadFromString(
    std::string_view toml_text, std::string_view source_label,
    Domain::PreviewInteractionConfig base_config) {
    PreviewInteractionsLoadResult result;
    result.config = std::move(base_config);

    try {
        const toml::table root = toml::parse(toml_text, source_label);
        static constexpr std::array<std::string_view, 5> kSections = {
            "attributes", "snow_footprints", "swimming", "client_ids", "server_ids"
        };
        warnUnknownKeys(root, {}, kSections, result.warnings);
        parseAttributes(root, result.config.attributes, result.warnings);
        parseSnowAndSwimming(root, result.config.snow_footprints,
                             result.config.swimming, result.warnings);
        parseIdRuleSet(root, "client_ids", result.config.client_ids, result.warnings);
        parseIdRuleSet(root, "server_ids", result.config.server_ids, result.warnings);
        result.success = true;
    } catch (const toml::parse_error& err) {
        result.success = false;
        result.error = std::format("TOML parse error in '{}': {}", source_label, err.description());
    }
    return result;
}

} // namespace MapEditor::IO
