#pragma once

#include "Domain/LightingSettings.h"
#include "Domain/Outfit.h"
#include "Domain/Position.h"
#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace MapEditor::Domain {

struct ViewportConfig {
    static constexpr int MIN_WIDTH = 15;
    static constexpr int MAX_WIDTH = 33;
    static constexpr int MIN_HEIGHT = 11;
    static constexpr int MAX_HEIGHT = 33;
    int visible_width = 15;
    int visible_height = 11;
};

[[nodiscard]] constexpr ViewportConfig sanitizeViewportConfig(ViewportConfig cfg) noexcept {
    cfg.visible_width = std::clamp(cfg.visible_width, ViewportConfig::MIN_WIDTH, ViewportConfig::MAX_WIDTH);
    cfg.visible_height = std::clamp(cfg.visible_height, ViewportConfig::MIN_HEIGHT, ViewportConfig::MAX_HEIGHT);
    if ((cfg.visible_width % 2) == 0) {
        cfg.visible_width = (cfg.visible_width < ViewportConfig::MAX_WIDTH)
            ? cfg.visible_width + 1
            : ViewportConfig::MAX_WIDTH;
    }
    if ((cfg.visible_height % 2) == 0) {
        cfg.visible_height = (cfg.visible_height < ViewportConfig::MAX_HEIGHT)
            ? cfg.visible_height + 1
            : ViewportConfig::MAX_HEIGHT;
    }
    return cfg;
}

struct FloorFadeConfig {
    int fade_duration_ms = 500;
    int shadow_floor_intensity = 50; // 0..100% underground darkness over lower floors
};

enum class PreviewOverrideKind : uint8_t {
    ReplaceItem,
    InvertDoorFlags,
};

/**
 * Single transient item-ID substitution in In-Game Preview (zero ChunkedMap mutation).
 * Covers toggled doors/windows, lights, levers, opened holes, step switches, and timed
 * snow footprints on the same tile without interfering with sibling items.
 */
struct PreviewItemOverride {
    uint32_t original_server_id = 0;
    PreviewOverrideKind kind = PreviewOverrideKind::ReplaceItem;
    uint16_t target_server_id = 0;
    std::optional<int64_t> remaining_ms = std::nullopt;
    bool clear_on_step_out = false;
};

using TileOverrideList = std::vector<PreviewItemOverride>;

struct PreviewTileOverrides {
    std::unordered_map<uint64_t, TileOverrideList> by_tile;

    [[nodiscard]] bool empty() const noexcept { return by_tile.empty(); }

    [[nodiscard]] const TileOverrideList* findTile(uint64_t packed_pos) const noexcept {
        if (by_tile.empty()) return nullptr;
        const auto it = by_tile.find(packed_pos);
        return (it != by_tile.end()) ? &it->second : nullptr;
    }

    [[nodiscard]] static const PreviewItemOverride* findInTile(
        const TileOverrideList* list, uint32_t original_server_id) noexcept {
        if (!list) return nullptr;
        for (const auto& entry : *list) {
            if (entry.original_server_id == original_server_id) return &entry;
        }
        return nullptr;
    }

    [[nodiscard]] const PreviewItemOverride* findItem(
        uint64_t packed_pos, uint32_t original_server_id) const noexcept {
        return findInTile(findTile(packed_pos), original_server_id);
    }

    [[nodiscard]] bool hasItem(uint64_t packed_pos, uint32_t original_server_id) const noexcept {
        return findItem(packed_pos, original_server_id) != nullptr;
    }

    [[nodiscard]] bool hasAnyAt(uint64_t packed_pos) const noexcept {
        return findTile(packed_pos) != nullptr;
    }

    bool toggleItem(uint64_t packed_pos, uint32_t original_server_id,
                    uint16_t target_server_id,
                    PreviewOverrideKind kind = PreviewOverrideKind::ReplaceItem) {
        auto& list = by_tile[packed_pos];
        for (auto it = list.begin(); it != list.end(); ++it) {
            if (it->original_server_id == original_server_id) {
                list.erase(it);
                if (list.empty()) by_tile.erase(packed_pos);
                return false;
            }
        }
        list.push_back(PreviewItemOverride{
            .original_server_id = original_server_id,
            .kind = kind,
            .target_server_id = target_server_id,
            .remaining_ms = std::nullopt,
            .clear_on_step_out = false,
        });
        return true;
    }

    void setTimedItem(uint64_t packed_pos, uint32_t original_server_id,
                      uint16_t target_server_id, int64_t duration_ms) {
        upsert(packed_pos, PreviewItemOverride{
            .original_server_id = original_server_id,
            .kind = PreviewOverrideKind::ReplaceItem,
            .target_server_id = target_server_id,
            .remaining_ms = std::max<int64_t>(1, duration_ms),
            .clear_on_step_out = false,
        });
    }

    void setStepSwitch(uint64_t packed_pos, uint32_t original_server_id,
                       uint16_t target_server_id) {
        upsert(packed_pos, PreviewItemOverride{
            .original_server_id = original_server_id,
            .kind = PreviewOverrideKind::ReplaceItem,
            .target_server_id = target_server_id,
            .remaining_ms = std::nullopt,
            .clear_on_step_out = true,
        });
    }

    void clearStepSwitchesAt(uint64_t packed_pos) {
        const auto it = by_tile.find(packed_pos);
        if (it == by_tile.end()) return;
        auto& list = it->second;
        std::erase_if(list, [](const PreviewItemOverride& e) { return e.clear_on_step_out; });
        if (list.empty()) by_tile.erase(it);
    }

    void clearAllStepSwitches() {
        for (auto it = by_tile.begin(); it != by_tile.end();) {
            std::erase_if(it->second, [](const PreviewItemOverride& e) { return e.clear_on_step_out; });
            if (it->second.empty()) it = by_tile.erase(it);
            else ++it;
        }
    }

    void tickTimed(int64_t dt_ms) {
        if (dt_ms <= 0 || by_tile.empty()) return;
        for (auto it = by_tile.begin(); it != by_tile.end();) {
            auto& list = it->second;
            for (auto& entry : list) {
                if (entry.remaining_ms.has_value()) {
                    *entry.remaining_ms -= dt_ms;
                }
            }
            std::erase_if(list, [](const PreviewItemOverride& e) {
                return e.remaining_ms.has_value() && *e.remaining_ms <= 0;
            });
            if (list.empty()) it = by_tile.erase(it);
            else ++it;
        }
    }

    void clear() noexcept { by_tile.clear(); }

private:
    void upsert(uint64_t packed_pos, const PreviewItemOverride& desired) {
        auto& list = by_tile[packed_pos];
        for (auto& entry : list) {
            if (entry.original_server_id == desired.original_server_id) {
                entry = desired;
                return;
            }
        }
        list.push_back(desired);
    }
};

struct PreviewPlayerProfile {
    Outfit outfit{
        .lookType = 128,
        .lookItem = 0,
        .lookHead = 78,
        .lookBody = 116,
        .lookLegs = 95,
        .lookFeet = 76,
        .lookAddons = 0,
        .lookMount = 0
    };
    std::string nickname = "Explorer";
    int32_t speed = 220;
    bool show_nameplate = true;
    bool show_bars = true;
};

struct PreviewPlayerState {
    Position pos{0, 0, 7};
    Position prev_pos{0, 0, 7};
    bool spawned = false;
    uint8_t direction = 2; // South (N=0, E=1, S=2, W=3)
    Outfit outfit{
        .lookType = 128,
        .lookItem = 0,
        .lookHead = 78,
        .lookBody = 116,
        .lookLegs = 95,
        .lookFeet = 76,
        .lookAddons = 0,
        .lookMount = 0
    };
    std::string nickname = "Explorer";
    int32_t speed = 220; // Clamped to [10..1500]
    bool no_clip = false;
    bool swimming = false;
    bool show_nameplate = true;
    bool show_bars = true;
    PlayerLightConfig light;

    // Transient walk & animation state (never mutates ChunkedMap)
    bool walking = false;
    bool diagonal_step = false;
    int64_t step_duration_ms = 0;
    int64_t cardinal_duration_ms = 0;
    int64_t last_cardinal_duration_ms = 0;
    int64_t walk_elapsed_ms = 0;
    int64_t walk_anim_ms = 0;
    int64_t idle_grace_ms = 0;
    float walk_offset_x = 0.0f;
    float walk_offset_y = 0.0f;
    float to_elevation = 0.0f;
    float current_elevation = 0.0f;
    uint8_t last_step_dir = 2;
    std::vector<uint8_t> auto_walk_path;
    bool has_pending_rmb = false;
    Position pending_rmb_pos{0, 0, 0};

    // Preview-only item overrides (doors, windows, lights, levers, holes, switches, footprints)
    PreviewTileOverrides preview_overrides;
};

struct GamePreviewState {
    bool is_open = false;
    bool sync_with_editor_camera = false;
    Position locked_pos{0, 0, 7};
    ViewportConfig viewport;
    FloorFadeConfig floor_fade;
    PreviewPlayerState player;
    bool lighting_enabled = true;
    WorldLight server_light{250, 215};
    int client_ambient_percent = 0;
};

struct IngamePreviewState {
    bool initialized = false;
    bool is_open = false;
    int32_t locked_x = 0;
    int32_t locked_y = 0;
    int16_t locked_z = 7;
    int width_tiles = 15;
    int height_tiles = 11;
    GamePreviewState game_state;
};

} // namespace MapEditor::Domain
