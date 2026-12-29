// Config.h - Centralized Configuration Constants
// Single source of truth for all magic numbers and configuration values
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace MapEditor::Config {

// ============================================================================
// APPLICATION METADATA
// ============================================================================
inline constexpr const char* APP_VERSION = "2.4.1";

// ============================================================================
// RENDERING CONFIGURATION
// ============================================================================
namespace Rendering {
// Tile/Sprite dimensions (Tibia standard)
inline constexpr int TILE_DIMENSION = 32;
inline constexpr float TILE_SIZE = static_cast<float>(TILE_DIMENSION);
inline constexpr uint32_t SPRITE_SIZE = TILE_DIMENSION;

// Texture Atlas configuration
inline constexpr int ATLAS_SIZE = 4096;
inline constexpr int SPRITES_PER_ROW = ATLAS_SIZE / SPRITE_SIZE; // 128
inline constexpr int SPRITES_PER_LAYER =
    SPRITES_PER_ROW * SPRITES_PER_ROW; // 16384
inline constexpr int MAX_ATLAS_LAYERS = 64;

// Wall outline rendering
inline constexpr float WALL_OUTLINE_WIDTH = 2.0f;
inline constexpr float WALL_CONN_COLOR_R = 1.0f;
inline constexpr float WALL_CONN_COLOR_G = 1.0f;
inline constexpr float WALL_CONN_COLOR_B = 0.0f;
inline constexpr float WALL_CONN_COLOR_A = 0.8f;

// Viewport
inline constexpr struct {
  float r, g, b, a;
} VIEWPORT_CLEAR = {0.12f, 0.12f, 0.12f, 1.0f};

// Thresholds
inline constexpr float ANIMATION_ZOOM_THRESHOLD = 0.2f;
inline constexpr float MAX_TILE_ELEVATION = 24.0f;
inline constexpr uint32_t LEGACY_ITEM_FRAME_MS = 500u;
inline constexpr float GHOST_ITEM_ALPHA = 0.5f;
inline constexpr float DEFAULT_SHADE_ALPHA = 0.5f;

// Level of Detail (LOD) Configuration
namespace LOD {
inline constexpr float THRESHOLD = 0.20f; // Global trigger for LOD mode
}
} // namespace Rendering

// ============================================================================
// CAMERA CONFIGURATION
// ============================================================================
namespace Camera {
inline constexpr float MIN_ZOOM = 0.025f;
inline constexpr float MAX_ZOOM = 4.0f;
inline constexpr float ZOOM_STEP = 0.1f;
inline constexpr float ZOOM_SENSITIVITY = 0.15f;
// Default camera position
inline constexpr float DEFAULT_CENTER_X = 1000.0f;
inline constexpr float DEFAULT_CENTER_Y = 1000.0f;
inline constexpr int16_t DEFAULT_CENTER_Z = 7;
} // namespace Camera

// ============================================================================
// MAP CONFIGURATION
// ============================================================================
namespace Map {
inline constexpr int MIN_SIZE = 64;
inline constexpr int MAX_SIZE = 65535;
inline constexpr int16_t MIN_FLOOR = 0;
inline constexpr int16_t MAX_FLOOR = 15;
inline constexpr int GROUND_LAYER = 7;
inline constexpr uint16_t DEFAULT_MAP_SIZE = 16384;
} // namespace Map

// ============================================================================
// SPAWN CONFIGURATION
// ============================================================================
namespace Spawn {
inline constexpr int MIN_RADIUS = 1;
inline constexpr int MAX_RADIUS = 256;
inline constexpr int DEFAULT_RADIUS = 3;
inline constexpr int MIN_SPAWN_TIME = 10;
inline constexpr int MAX_SPAWN_TIME = 86400;
inline constexpr int DEFAULT_SPAWN_TIME = 60;
inline constexpr int MIN_CREATURE_WEIGHT = 0;
inline constexpr int MAX_CREATURE_WEIGHT = 100000;
inline constexpr int DEFAULT_CREATURE_WEIGHT = 0;
} // namespace Spawn

// ============================================================================
// PERFORMANCE CONFIGURATION
// ============================================================================
namespace Performance {
// Sprite batching
inline constexpr int MAX_ATLASES = 64;

// Batched sprite upload
inline constexpr int MAX_SPRITES_PER_UPLOAD = 1024;

// Multi-draw indirect
inline constexpr int MAX_DRAW_COMMANDS = 8192;

// Chunk/cache sizing
inline constexpr int CHUNK_SIZE = 32;
inline constexpr float OVERLAY_ZOOM_THRESHOLD =
    0.2f; // Hide detailed overlays at very low zoom

// Reserve capacities
inline constexpr size_t WALL_VERTICES_RESERVE = 512;
inline constexpr size_t TOOLTIP_TEXT_RESERVE = 128;
inline constexpr size_t MISSING_SPRITES_RESERVE = 64;

// Visible chunk estimate for sprite batch pre-allocation
inline constexpr size_t DEFAULT_VISIBLE_CHUNK_ESTIMATE = 100;

// Async sprite loading
inline constexpr size_t SPRITE_LOADER_THREADS = 8;
} // namespace Performance

// ============================================================================
// UI CONFIGURATION
// ============================================================================
namespace UI {
// Dialog button widths
inline constexpr float DIALOG_BUTTON_WIDTH = 100.0f;

// Modal dialog dimensions (NewMap)
inline constexpr float NEW_MAP_DIALOG_W = 680.0f;
inline constexpr float NEW_MAP_DIALOG_H = 330.0f;
inline constexpr float MODAL_BUTTON_W = 120.0f;

// Size presets for New Map dialog (powers of 2 + max)
inline constexpr std::array<uint16_t, 9> SIZE_PRESETS = {
    256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65000};
inline constexpr int SIZE_PRESET_COUNT = static_cast<int>(SIZE_PRESETS.size());

// Performance thresholds
inline constexpr float FPS_WARNING_THRESHOLD = 30.0f;
inline constexpr float FPS_HIGH_PERF_THRESHOLD = 59.0f;

// Colors in ImVec4 (R, G, B, A)
inline constexpr struct {
  float r, g, b, a;
} MODIFIED_INDICATOR_COLOR = {1.0f, 0.8f, 0.2f, 1.0f}; // Warning Yellow
} // namespace UI

// ============================================================================
// DATA/FILE CONFIGURATION
// ============================================================================
namespace Data {
inline constexpr size_t MAX_RECENT_MAPS = 10;
inline constexpr size_t MAX_RECENT_FILES = 10;
inline constexpr size_t FILE_BUFFER_SIZE =
    262144; // 256KB for large file performance
} // namespace Data

// ============================================================================
// INGAME PREVIEW CONFIGURATION
// ============================================================================
namespace Preview {
// Default dimensions
inline constexpr int WIDTH_TILES = 15;
inline constexpr int HEIGHT_TILES = 11;
} // namespace Preview

// ============================================================================
// OVERLAY/SELECTION COLORS (ImU32 format: 0xAABBGGRR)
// ============================================================================
namespace Colors {
// Helper to create ImU32 color from RGBA at compile time
constexpr uint32_t MakeColor(int r, int g, int b, int a) {
  return (static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(b) << 16) |
         (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(r);
}

// Selection overlay - tile (smart mode)
inline constexpr unsigned int TILE_SELECT_FILL = MakeColor(0, 255, 255, 80);
inline constexpr unsigned int TILE_SELECT_BORDER = MakeColor(0, 255, 255, 200);

// Selection overlay - pixel-perfect mode
inline constexpr unsigned int PIXEL_SELECT_BORDER = MakeColor(255, 255, 0, 200);

// Map panel
inline constexpr unsigned int MAP_BACKGROUND = MakeColor(30, 30, 30, 255);
inline constexpr unsigned int GRID_LINE = MakeColor(60, 60, 60, 100);
inline constexpr unsigned int INFO_TEXT_BG = MakeColor(0, 0, 0, 180);
inline constexpr unsigned int INFO_TEXT = MakeColor(255, 255, 255, 255);

// Spawn radius border (Solid Magenta)
inline constexpr unsigned int SPAWN_RADIUS_BORDER =
    MakeColor(255, 0, 255, 255);                         // Solid Magenta
inline constexpr float SPAWN_RADIUS_BORDER_WIDTH = 3.0f; // Thicker border

// Spawn radius tint (Magenta Tint)
// R, G, B components for tinting (0-1.0 range used in shader/batch)
inline constexpr float SPAWN_RADIUS_TINT_R = 1.0f; // Magenta R
inline constexpr float SPAWN_RADIUS_TINT_G = 0.0f; // Magenta G
inline constexpr float SPAWN_RADIUS_TINT_B = 1.0f; // Magenta B
inline constexpr float SPAWN_RADIUS_TINT_FACTOR =
    0.30f; // Higher opacity (easier to see)

// Creature Count Badge (Monster / Unified Spawn - Magenta)
inline constexpr unsigned int SPAWN_BADGE_BG =
    MakeColor(255, 0, 255, 255); // Solid Magenta
inline constexpr unsigned int SPAWN_BADGE_TEXT =
    MakeColor(255, 255, 255, 255); // White text
inline constexpr float SPAWN_BADGE_PADDING_X = 6.0f;
inline constexpr float SPAWN_BADGE_PADDING_Y = 2.0f;

// NPC Spawn colors (Orange / Amber #FF9900 - distinct from Monster Magenta)
inline constexpr unsigned int NPC_SPAWN_RADIUS_BORDER =
    MakeColor(255, 153, 0, 255); // Solid Orange (#FF9900)
inline constexpr float NPC_SPAWN_RADIUS_TINT_R = 1.0f;
inline constexpr float NPC_SPAWN_RADIUS_TINT_G = 0.60f;
inline constexpr float NPC_SPAWN_RADIUS_TINT_B = 0.0f;
inline constexpr unsigned int NPC_SPAWN_BADGE_BG =
    MakeColor(255, 153, 0, 255); // Solid Orange (#FF9900)

// Tooltip colors
inline constexpr unsigned int TOOLTIP_WAYPOINT_BG = MakeColor(0, 200, 0, 220);
inline constexpr unsigned int TOOLTIP_NORMAL_BG = MakeColor(238, 232, 170, 220);
inline constexpr unsigned int TOOLTIP_BORDER = MakeColor(0, 0, 0, 200);
inline constexpr unsigned int TOOLTIP_TEXT = MakeColor(0, 0, 0, 255);
inline constexpr unsigned int TOOLTIP_WAYPOINT_TEXT = MakeColor(0, 100, 0, 255);
inline constexpr unsigned int PARCHMENT_BG = MakeColor(245, 230, 196, 255);
inline constexpr unsigned int PARCHMENT_BORDER = MakeColor(101, 67, 33, 255);
inline constexpr unsigned int PARCHMENT_TEXT = MakeColor(60, 40, 20, 255);

// Invalid item placeholder colors (float RGB for TileRenderer)
inline constexpr float INVALID_CREATURE_R =
    1.0f; // MAGENTA for missing creature types
inline constexpr float INVALID_CREATURE_G = 0.0f;
inline constexpr float INVALID_CREATURE_B = 1.0f;
} // namespace Colors

// ============================================================================
// WINDOW DEFAULTS
// ============================================================================
namespace Window {
inline constexpr int DEFAULT_WIDTH = 1280;
inline constexpr int DEFAULT_HEIGHT = 720;
} // namespace Window

} // namespace MapEditor::Config
