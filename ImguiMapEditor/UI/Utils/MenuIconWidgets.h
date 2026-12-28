#pragma once

#include "Core/TextureHandle.h"
#include "Core/TileIndicatorTypes.h"
#include <imgui.h>

namespace MapEditor::UI::Utils {

struct MenuVisualIcon {
  const char *faGlyph = nullptr;
  Core::TextureHandle texture{};
  float texWidth = 0.0f;
  float texHeight = 0.0f;
  Core::TileIndicatorType indicator = Core::TileIndicatorType::None;

  [[nodiscard]] bool hasCustomVisual() const noexcept {
    return texture.isValid() || indicator != Core::TileIndicatorType::None;
  }

  [[nodiscard]] static MenuVisualIcon fromGlyph(const char *glyph) noexcept {
    return {.faGlyph = glyph};
  }

  [[nodiscard]] static MenuVisualIcon
  fromTexture(Core::TextureHandle tex, float w, float h,
              const char *fallbackGlyph = nullptr) noexcept {
    return {.faGlyph = fallbackGlyph,
            .texture = tex,
            .texWidth = w,
            .texHeight = h};
  }

  [[nodiscard]] static MenuVisualIcon
  fromIndicator(Core::TileIndicatorType type,
                const char *fallbackGlyph = nullptr) noexcept {
    return {.faGlyph = fallbackGlyph, .indicator = type};
  }
};

struct ClickableSubmenuResult {
  bool menuOpen = false;
  bool headerClicked = false;
};

/**
 * Renders a vertically-aligned menu item using Dear ImGui's native MenuColumns
 * icon slot. Supports FontAwesome glyphs, GPU sprite textures, and
 * TileIndicator badges with identical column alignment across the entire menu.
 */
[[nodiscard]] bool menuItemWithIcon(const char *label,
                                    const MenuVisualIcon &icon,
                                    const char *shortcut = nullptr,
                                    bool selected = false,
                                    bool enabled = true);

/**
 * Renders a submenu header using Dear ImGui's native MenuColumns icon slot.
 * Hovering opens the child submenu normally; clicking (press + release) on the
 * header itself sets `headerClicked = true` so callers can trigger a default
 * primary action while keeping the expandable submenu available on hover.
 */
[[nodiscard]] ClickableSubmenuResult
beginClickableMenuWithIcon(const char *label, const MenuVisualIcon &icon,
                           ImGuiID &pressedHeaderId, bool enabled = true);

} // namespace MapEditor::UI::Utils
