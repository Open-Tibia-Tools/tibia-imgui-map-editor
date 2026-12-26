#pragma once

#include <cstdint>
#include <vector>

namespace MapEditor::Domain {

struct PreviewIdPair {
    uint16_t from_id = 0;
    uint16_t to_id = 0;
    bool operator==(const PreviewIdPair&) const noexcept = default;
};

struct PreviewAttributeRules {
    bool auto_detect_doors = true;
    bool auto_detect_decay_holes = true;
};

struct PreviewSnowFootprintRules {
    static constexpr int64_t kDefaultDurationMs = 10000;
    static constexpr int64_t kMinDurationMs = 1000;

    bool enabled = true;
    int64_t default_duration_ms = kDefaultDurationMs;
};

struct PreviewSwimmingRules {
    static constexpr uint16_t kDefaultSwimLookType = 267;

    bool enabled = true;
    uint16_t swim_look_type = kDefaultSwimLookType;
};

/**
 * Explicit item-ID rule set used for both [client_ids] (canonical Tibia client IDs,
 * universal across OTB and Protobuf versions) and [server_ids] (custom server overrides).
 */
struct PreviewIdRuleSet {
    std::vector<uint16_t> up_ladders;
    std::vector<uint16_t> down_uses;
    std::vector<uint16_t> rope_spots;
    std::vector<uint16_t> static_door_ids;
    std::vector<uint16_t> swim_grounds;
    std::vector<PreviewIdPair> hole_pairs;
    std::vector<PreviewIdPair> window_pairs;
    std::vector<PreviewIdPair> light_pairs;
    std::vector<PreviewIdPair> lever_pairs;
    std::vector<PreviewIdPair> pressure_switch_pairs;
    std::vector<PreviewIdPair> snow_footprint_pairs;
};

/**
 * Data-driven In-Game Preview interaction configuration loaded from
 * data/preview_items.toml (with optional user config override).
 * Strictly attribute- and ID-driven: zero hardcoded item IDs in C++ and zero
 * name/description heuristics.
 */
struct PreviewInteractionConfig {
    PreviewAttributeRules attributes;
    PreviewSnowFootprintRules snow_footprints;
    PreviewSwimmingRules swimming;
    PreviewIdRuleSet client_ids;
    PreviewIdRuleSet server_ids;

    [[nodiscard]] static PreviewInteractionConfig makeAttributeDefaults() noexcept {
        return PreviewInteractionConfig{};
    }
};

} // namespace MapEditor::Domain
