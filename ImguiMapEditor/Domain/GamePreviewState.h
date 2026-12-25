#pragma once

#include "Domain/LightingSettings.h"
#include "Domain/Outfit.h"
#include "Domain/Position.h"
#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_set>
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

    // Preview-only opened doors & shovel holes packed via Position::pack()
    std::unordered_set<uint64_t> opened_preview_tiles;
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
