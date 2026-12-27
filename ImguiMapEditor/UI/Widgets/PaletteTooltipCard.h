#pragma once

#include "Core/UiAnimationMode.h"
#include "Services/AppSettings.h"
#include "UI/Helpers/BrushTooltipLayout.h"
#include "UI/Helpers/BrushTooltipModel.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace MapEditor::Brushes {
class BrushRegistry;
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
class UiSpriteFactory;
} // namespace MapEditor::Services

namespace MapEditor::UI {

/**
 * Optional semantic footer banner rendered inside the same beveled tooltip card
 * (e.g. visual similarity breakdown without splitting into a second tooltip).
 */
struct TooltipFooterBanner {
  bool visible = false;
  int score_pct = 0;
  std::string primary_line;
  std::string secondary_line;
};

/**
 * Parameters for rendering a 1:1 REDUX-WX brush preview tooltip card.
 * Populate `sourcePalette` / `sourceTileset` in search or Filter-all mode to
 * display the full-width origin and double-click jump footer.
 */
struct PaletteTooltipRenderParams {
  const Brushes::IBrush *brush = nullptr;
  uint16_t rawItemId = 0;
  const Brushes::BrushRegistry *brushRegistry = nullptr;
  Services::ClientDataService *clientData = nullptr;
  const Services::TechnicalItemRegistry *technicalItems = nullptr;
  Services::SpriteManager *spriteManager = nullptr;
  UiAnimationMode uiAnimationMode = UiAnimationMode::OnHover;
  int tileSize = Services::AppSettings::DEFAULT_PALETTE_TOOLTIP_TILE_SIZE;
  int64_t elapsedMs = 0;
  double nowSeconds = 0.0;
  std::optional<bool> isLightTheme{};
  std::string_view sourcePalette{};
  std::string_view sourceTileset{};
  bool showJumpHint = false;
  TooltipFooterBanner footer_banner{};
};

/**
 * REDUX-WX HoverDelay state machine and zero-allocation steady-hover cache for
 * the palette brush preview tooltip card.
 */
class PaletteTooltipCard {
public:
  using TooltipFooterBanner = MapEditor::UI::TooltipFooterBanner;
  /**
   * Unified hover delay tracker for either a brush pointer or a raw server item
   * ID (zero BrushRegistry mutation on hover).
   */
  [[nodiscard]] bool updateHoverTarget(const Brushes::IBrush *hoveredBrush,
                                       uint16_t serverItemId, double nowSeconds,
                                       int delayMs) noexcept;

  /**
   * Hides the active tooltip and suppresses re-showing until the cursor leaves
   * the clicked brush or moves onto a different brush.
   */
  void onClick(const Brushes::IBrush *clickedBrush = nullptr) noexcept;
  void onClickItem(uint16_t clickedServerItemId) noexcept;

  /**
   * Dismisses the tooltip on mouse wheel scroll and invalidates cached data.
   */
  void onWheel() noexcept;

  /**
   * Dismisses the tooltip and invalidates cached data when the grid list
   * rebuilds (tileset switch, filter/sort change, or drag reorder).
   */
  void onListRebuilt() noexcept;

  /**
   * Clears hover tracking state and invalidates cached card/layout data.
   */
  void reset() noexcept;

  [[nodiscard]] const Brushes::IBrush *getHoveredBrush() const noexcept {
    return hoveredBrush_;
  }

  [[nodiscard]] bool isShown() const noexcept { return shown_; }

  [[nodiscard]] bool isSuppressed() const noexcept {
    return suppressedUntilLeave_;
  }

  [[nodiscard]] double shownElapsedMs(double nowSeconds) const noexcept;

  /**
   * Renders the cached tooltip card via ImGui::BeginTooltip() and
   * renderTooltipLayout() with zero heap allocations on steady hover frames.
   */
  void renderTooltip(const PaletteTooltipRenderParams &params);

private:
  struct CacheKey {
    const Brushes::IBrush *brush = nullptr;
    uint16_t rawItemId = 0;
    const Brushes::BrushRegistry *brushRegistry = nullptr;
    const Services::ClientDataService *clientData = nullptr;
    const Services::TechnicalItemRegistry *technicalItems = nullptr;
    size_t clientItemCount = 0;
    const Services::UiSpriteFactory *spriteFactory = nullptr;
    std::string sourcePalette;
    std::string sourceTileset;
    bool showJumpHint = false;
    int tileSize = Services::AppSettings::DEFAULT_PALETTE_TOOLTIP_TILE_SIZE;
    float dpiScale = 1.0f;
    float fontSize = 15.0f;
    bool isLightTheme = false;

    [[nodiscard]] bool matches(const Brushes::IBrush *inBrush,
                               uint16_t inRawItemId,
                               const Brushes::BrushRegistry *inRegistry,
                               const Services::ClientDataService *inClientData,
                               const Services::TechnicalItemRegistry *inTechItems,
                               size_t inClientItemCount,
                               const Services::UiSpriteFactory *inSpriteFactory,
                               std::string_view inSourcePalette,
                               std::string_view inSourceTileset,
                               bool inShowJumpHint, int inTileSize,
                               float inDpiScale, float inFontSize,
                               bool inIsLightTheme) const noexcept;
  };

  void invalidateCache() noexcept;
  void ensureCardAndLayoutCache(const PaletteTooltipRenderParams &params,
                                float dpiScale, float fontSize,
                                bool isLightTheme);

  const Brushes::IBrush *hoveredBrush_ = nullptr;
  uint16_t hoveredItemId_ = 0;
  double hoverStartTime_ = 0.0;
  bool shown_ = false;
  double shownStartTime_ = 0.0;
  bool suppressedUntilLeave_ = false;

  bool cacheValid_ = false;
  CacheKey cachedKey_{};
  TooltipCardData cachedCard_{};
  TooltipCardLayout cachedLayout_{};
};

} // namespace MapEditor::UI
