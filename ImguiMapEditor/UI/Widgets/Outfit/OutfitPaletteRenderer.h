#pragma once

#include "Domain/Outfit.h"
#include <cstdint>
#include <imgui.h>
#include <random>
#include <string_view>

namespace MapEditor {

namespace Rendering {
class Texture;
} // namespace Rendering

namespace Services {
class ClientDataService;
class SpriteManager;
} // namespace Services

namespace UI {
struct SlotChromeColors;
} // namespace UI

namespace UI::OutfitWidgets {

inline constexpr int kPaletteColorCount = 19 * 7; // 133 Tibia outfit colors

struct ColorPaletteOptions {
  bool show_summary = true;
  bool show_randomize = true;
  bool compact = false;
  const char *id_scope = "OutfitPalette";
  std::mt19937 *rng = nullptr;
};

[[nodiscard]] int64_t nowMs() noexcept;
[[nodiscard]] const char *directionName(uint8_t dir) noexcept;
[[nodiscard]] ImVec4 unpackOutfitRgb(uint32_t rgb) noexcept;

// Theme-aware checkerboard backdrop that maintains crisp contrast on both
// Light and Dark editor themes.
void drawCheckerBackdrop(ImDrawList *dl, ImVec2 min_p, ImVec2 max_p,
                         float cell);

void drawFittedTexture(ImDrawList *dl, const Rendering::Texture *tex,
                       ImVec2 box_min, ImVec2 box_max, float pad,
                       const char *empty_label = "No Preview");

[[nodiscard]] bool drawBrowserCard(
    const char *id, const Rendering::Texture *tex, std::string_view caption,
    std::string_view tooltip, float card_w, float thumb_sz, bool selected,
    const SlotChromeColors *pre_resolved = nullptr);

[[nodiscard]] float calcOutfitPartRowMinWidth() noexcept;

// Renders the 4-part selector (Head/Primary/Secondary/Detail) and 19x7 Tibia
// 133-color palette (indices 0..132). Returns true if any channel changed.
[[nodiscard]] bool drawColorPalette(uint8_t &head, uint8_t &body, uint8_t &legs,
                                    uint8_t &feet, int &selected_part,
                                    const ColorPaletteOptions &opts = {});

[[nodiscard]] bool drawColorPalette(Domain::Outfit &outfit, int &selected_part,
                                    const ColorPaletteOptions &opts = {});

// Renders [<] North/East/South/West [>] direction rotator. Returns true if changed.
[[nodiscard]] bool drawDirectionRotator(uint8_t &direction, float avail_width,
                                        const char *id_prefix = "Dir");

// Resolves animated outfit/mount preview texture (including mount-only when
// !show_outfit || lookType == 0 and show_mount && lookMount != 0).
[[nodiscard]] Rendering::Texture *resolvePreviewTexture(
    const Domain::Outfit &outfit, int dir, bool animate, int64_t elapsed_ms,
    const Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager, bool show_outfit = true,
    bool show_mount = true);

// Resolves a single browser card thumbnail for either an outfit or a mount.
[[nodiscard]] Rendering::Texture *resolveBrowserCardTexture(
    uint16_t entry_id, bool is_mount, bool use_mount_colors,
    const Domain::Outfit &colors_and_addons, bool animate, int64_t elapsed_ms,
    const Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager);

} // namespace UI::OutfitWidgets
} // namespace MapEditor
