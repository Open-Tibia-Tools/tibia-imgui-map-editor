#pragma once

#include "Domain/PreviewInteractionRules.h"
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace MapEditor::Domain {
class ItemDefinitionStore;
} // namespace MapEditor::Domain

namespace MapEditor::Services::GamePreview {

struct SnowFootprintTransform {
    uint16_t target_id = 0;
    int64_t duration_ms = Domain::PreviewSnowFootprintRules::kDefaultDurationMs;
};

/**
 * Precomputed O(1) lookup tables for In-Game Preview interactions built strictly from
 * ItemDefinitionStore attributes (door flags, floorchange, decayTo, duration) and
 * explicit client_id / server_id tables loaded from data/preview_items.toml.
 * Contains zero hardcoded item IDs and zero name/description heuristics.
 */
class PreviewInteractionCatalog {
public:
    void clear() noexcept;

    void rebuild(const Domain::ItemDefinitionStore& store,
                 const Domain::PreviewInteractionConfig& config,
                 const std::unordered_map<uint16_t, uint16_t>& wall_door_toggles);

    void registerDoorOrWindowToggle(uint16_t from_id, uint16_t to_id);

    [[nodiscard]] uint16_t resolveDoorOrWindowToggle(uint32_t server_id) const noexcept;
    [[nodiscard]] uint16_t resolveLightToggle(uint32_t server_id) const noexcept;
    [[nodiscard]] uint16_t resolveLeverToggle(uint32_t server_id) const noexcept;
    [[nodiscard]] uint16_t resolveOpenedHole(uint32_t server_id) const noexcept;
    [[nodiscard]] uint16_t resolvePressureSwitchToggle(uint32_t server_id) const noexcept;
    [[nodiscard]] std::optional<SnowFootprintTransform> resolveSnowFootprint(
        uint32_t server_id) const noexcept;

    [[nodiscard]] bool isDoorOrWindow(uint32_t server_id) const noexcept;
    [[nodiscard]] bool isStaticDoor(uint32_t server_id) const noexcept;
    [[nodiscard]] bool isOpenableHole(uint32_t server_id) const noexcept;
    [[nodiscard]] bool isUpLadder(uint32_t server_id) const noexcept;
    [[nodiscard]] bool isDownUse(uint32_t server_id) const noexcept;
    [[nodiscard]] bool isRopeSpot(uint32_t server_id) const noexcept;
    [[nodiscard]] bool isSwimGround(uint32_t server_id) const noexcept;

    [[nodiscard]] bool isSwimmingEnabled() const noexcept { return swimming_enabled_; }
    [[nodiscard]] uint16_t getSwimLookType() const noexcept { return swim_look_type_; }
    [[nodiscard]] bool isSnowFootprintsEnabled() const noexcept {
        return snow_footprints_enabled_;
    }

private:
    std::unordered_map<uint16_t, uint16_t> door_window_toggles_;
    std::unordered_map<uint16_t, uint16_t> light_toggles_;
    std::unordered_map<uint16_t, uint16_t> lever_toggles_;
    std::unordered_map<uint16_t, uint16_t> hole_open_map_;
    std::unordered_map<uint16_t, uint16_t> pressure_switch_toggles_;
    std::unordered_map<uint16_t, SnowFootprintTransform> snow_footprints_;

    std::unordered_set<uint16_t> up_ladders_;
    std::unordered_set<uint16_t> down_uses_;
    std::unordered_set<uint16_t> rope_spots_;
    std::unordered_set<uint16_t> static_doors_;
    std::unordered_set<uint16_t> swim_grounds_;

    bool swimming_enabled_ = true;
    uint16_t swim_look_type_ = Domain::PreviewSwimmingRules::kDefaultSwimLookType;
    bool snow_footprints_enabled_ = true;
};

} // namespace MapEditor::Services::GamePreview
