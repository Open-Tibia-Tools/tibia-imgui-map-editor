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

enum class PreviewControlMode : uint8_t {
    PlayerWalk,
    FollowCursor
};

enum class ViewportAspectMode : uint8_t {
    Classic,
    FillCrop,
    Widescreen
};

enum class FloorViewMode : uint8_t {
    Fade,
    Normal,
    Locked,
    Always,
    AlwaysTransparent
};

struct ViewportConfig {
    int visible_width = 15;
    int visible_height = 11;
    ViewportAspectMode aspect_mode = ViewportAspectMode::Classic;
};

[[nodiscard]] constexpr ViewportConfig sanitizeViewportConfig(ViewportConfig cfg) noexcept {
    cfg.visible_width = std::clamp(cfg.visible_width, 3, 31);
    cfg.visible_height = std::clamp(cfg.visible_height, 3, 23);
    if ((cfg.visible_width % 2) == 0) {
        cfg.visible_width = (cfg.visible_width < 31) ? cfg.visible_width + 1 : 31;
    }
    if ((cfg.visible_height % 2) == 0) {
        cfg.visible_height = (cfg.visible_height < 23) ? cfg.visible_height + 1 : 23;
    }
    return cfg;
}

struct FloorFadeConfig {
    FloorViewMode mode = FloorViewMode::Fade;
    int fade_duration_ms = 500;
    int shadow_floor_intensity = 50; // 0..100% underground darkness over lower floors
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
    bool smooth_elevation = true;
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
    float from_elevation = 0.0f;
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
    PreviewControlMode control_mode = PreviewControlMode::PlayerWalk;
    Position locked_pos{0, 0, 7};
    ViewportConfig viewport;
    FloorFadeConfig floor_fade;
    PreviewPlayerState player;
    bool lighting_enabled = true;
    WorldLight server_light{250, 215};
    WorldLightPreset server_preset = WorldLightPreset::FullDay;
    int client_ambient_percent = 0;
};

} // namespace MapEditor::Domain
