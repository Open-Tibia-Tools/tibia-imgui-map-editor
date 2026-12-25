#include "UI/Widgets/PaletteTooltipCard.h"

#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Helpers/BrushTooltipCollector.h"
#include "UI/Widgets/PaletteTooltipPainter.h"

#include <algorithm>
#include <cmath>
#include <imgui.h>

namespace MapEditor::UI {
namespace {

constexpr float kMetricEpsilon = 1e-3f;

[[nodiscard]] bool nearlyEqual(float a, float b) noexcept {
  return std::abs(a - b) <= kMetricEpsilon;
}

[[nodiscard]] float resolveDpiScale() noexcept {
  if (ImGui::GetCurrentContext() == nullptr) {
    return 1.0f;
  }
  const float raw = ImGui::GetStyle().FontScaleDpi;
  return (std::isfinite(raw) && raw > 0.0f) ? std::max(0.5f, raw) : 1.0f;
}

} // namespace

bool PaletteTooltipCard::CacheKey::matches(
    const Brushes::IBrush *inBrush, uint16_t inRawItemId,
    const Brushes::BrushRegistry *inRegistry,
    const Services::ClientDataService *inClientData,
    const Services::TechnicalItemRegistry *inTechItems, size_t inClientItemCount,
    const Services::UiSpriteFactory *inSpriteFactory,
    std::string_view inSourcePalette, std::string_view inSourceTileset,
    bool inShowJumpHint, int inTileSize, float inDpiScale, float inFontSize,
    bool inIsLightTheme) const noexcept {
  return brush == inBrush && rawItemId == inRawItemId &&
         brushRegistry == inRegistry &&
         clientData == inClientData && technicalItems == inTechItems &&
         clientItemCount == inClientItemCount &&
         spriteFactory == inSpriteFactory &&
         sourcePalette == inSourcePalette &&
         sourceTileset == inSourceTileset &&
         showJumpHint == inShowJumpHint && tileSize == inTileSize &&
         nearlyEqual(dpiScale, inDpiScale) &&
         nearlyEqual(fontSize, inFontSize) && isLightTheme == inIsLightTheme;
}

bool PaletteTooltipCard::updateHoverTarget(const Brushes::IBrush *hoveredBrush,
                                           uint16_t serverItemId,
                                           double nowSeconds,
                                           int delayMs) noexcept {
  const uint16_t effectiveItemId = hoveredBrush ? 0u : serverItemId;
  if (!hoveredBrush && effectiveItemId == 0) {
    hoveredBrush_ = nullptr;
    hoveredItemId_ = 0;
    hoverStartTime_ = 0.0;
    shown_ = false;
    shownStartTime_ = 0.0;
    suppressedUntilLeave_ = false;
    return false;
  }

  if (hoveredBrush != hoveredBrush_ || effectiveItemId != hoveredItemId_) {
    hoveredBrush_ = hoveredBrush;
    hoveredItemId_ = effectiveItemId;
    hoverStartTime_ = nowSeconds;
    shown_ = false;
    shownStartTime_ = 0.0;
    suppressedUntilLeave_ = false;
  } else {
    if (suppressedUntilLeave_) {
      return false;
    }
    if (nowSeconds < hoverStartTime_) {
      hoverStartTime_ = nowSeconds;
    }
  }

  if (!shown_) {
    const bool ready = delayMs <= 0 || (nowSeconds - hoverStartTime_) * 1000.0 >=
                                           static_cast<double>(delayMs);
    if (!ready) {
      return false;
    }
    shown_ = true;
    shownStartTime_ = nowSeconds;
  } else if (nowSeconds < shownStartTime_) {
    shownStartTime_ = nowSeconds;
  }
  return true;
}

void PaletteTooltipCard::onClick(const Brushes::IBrush *clickedBrush) noexcept {
  if (clickedBrush) {
    hoveredBrush_ = clickedBrush;
    hoveredItemId_ = 0;
  }
  shown_ = false;
  shownStartTime_ = 0.0;
  suppressedUntilLeave_ = true;
}

void PaletteTooltipCard::onClickItem(uint16_t clickedServerItemId) noexcept {
  hoveredBrush_ = nullptr;
  hoveredItemId_ = clickedServerItemId;
  shown_ = false;
  shownStartTime_ = 0.0;
  suppressedUntilLeave_ = true;
}

void PaletteTooltipCard::onWheel() noexcept { reset(); }

void PaletteTooltipCard::onListRebuilt() noexcept { reset(); }

void PaletteTooltipCard::reset() noexcept {
  hoveredBrush_ = nullptr;
  hoveredItemId_ = 0;
  hoverStartTime_ = 0.0;
  shown_ = false;
  shownStartTime_ = 0.0;
  suppressedUntilLeave_ = false;
  invalidateCache();
}

double PaletteTooltipCard::shownElapsedMs(double nowSeconds) const noexcept {
  if (!shown_ || nowSeconds <= shownStartTime_) {
    return 0.0;
  }
  return (nowSeconds - shownStartTime_) * 1000.0;
}

void PaletteTooltipCard::invalidateCache() noexcept {
  cacheValid_ = false;
  cachedKey_.brush = nullptr;
  cachedKey_.rawItemId = 0;
  cachedKey_.brushRegistry = nullptr;
  cachedKey_.clientData = nullptr;
  cachedKey_.technicalItems = nullptr;
  cachedKey_.clientItemCount = 0;
  cachedKey_.spriteFactory = nullptr;
}

void PaletteTooltipCard::ensureCardAndLayoutCache(
    const PaletteTooltipRenderParams &params, float dpiScale, float fontSize,
    bool isLightTheme) {
  const int tileSize =
      Services::normalizePaletteTooltipTileSize(params.tileSize);
  const size_t clientItemCount =
      params.clientData ? params.clientData->getItemTypes().size() : 0u;
  const Services::UiSpriteFactory *spriteFactory =
      params.spriteManager ? &params.spriteManager->getUiSpriteFactory()
                           : nullptr;

  if (cacheValid_ &&
      cachedKey_.matches(params.brush, params.rawItemId, params.brushRegistry,
                         params.clientData, params.technicalItems,
                         clientItemCount, spriteFactory, params.sourcePalette,
                         params.sourceTileset, params.showJumpHint, tileSize,
                         dpiScale, fontSize, isLightTheme)) {
    return;
  }

  cachedKey_.brush = params.brush;
  cachedKey_.rawItemId = params.rawItemId;
  cachedKey_.brushRegistry = params.brushRegistry;
  cachedKey_.clientData = params.clientData;
  cachedKey_.technicalItems = params.technicalItems;
  cachedKey_.clientItemCount = clientItemCount;
  cachedKey_.spriteFactory = spriteFactory;
  cachedKey_.sourcePalette.assign(params.sourcePalette);
  cachedKey_.sourceTileset.assign(params.sourceTileset);
  cachedKey_.showJumpHint = params.showJumpHint;
  cachedKey_.tileSize = tileSize;
  cachedKey_.dpiScale = dpiScale;
  cachedKey_.fontSize = fontSize;
  cachedKey_.isLightTheme = isLightTheme;

  const TooltipCollectContext collectCtx{
      .brushRegistry = params.brushRegistry,
      .clientData = params.clientData,
      .technicalItems = params.technicalItems,
      .spriteFactory = spriteFactory,
      .sourcePalette = params.sourcePalette,
      .sourceTileset = params.sourceTileset,
      .showJumpHint = params.showJumpHint,
  };
  if (params.brush) {
    cachedCard_ = buildTooltipCardForBrush(*params.brush, collectCtx);
  } else {
    cachedCard_ = buildTooltipCardForRawItem(params.rawItemId, collectCtx);
  }

  const float tileSizeF = static_cast<float>(tileSize);
  const TooltipLayoutOptions layoutOptions{
      .tileSize = tileSizeF,
      .textMetrics = queryTooltipTextMetricsImGui(tileSizeF),
  };
  cachedLayout_ = computeTooltipCardLayout(
      cachedCard_,
      [tileSizeF](TooltipTextRole role, std::string_view text) {
        return measureTooltipTextImGui(role, text, tileSizeF);
      },
      dpiScale, layoutOptions);
  cacheValid_ = true;
}

void PaletteTooltipCard::renderTooltip(
    const PaletteTooltipRenderParams &params) {
  if ((!params.brush && params.rawItemId == 0) ||
      ImGui::GetCurrentContext() == nullptr) {
    return;
  }

  const float dpiScale = resolveDpiScale();
  const float fontSize = Typography::getBaseSize();
  const bool isLightTheme =
      params.isLightTheme.value_or(SemanticColors::IsLightTheme());

  ensureCardAndLayoutCache(params, dpiScale, fontSize, isLightTheme);
  if (!cacheValid_ || cachedLayout_.width <= 0.0f ||
      cachedLayout_.height <= 0.0f) {
    return;
  }

  // Dear ImGui v1.93.1 tooltips use PopupBorderSize (not WindowBorderSize),
  // WindowRounding, WindowPadding, and PopupBg. Zero them out so our custom
  // 3-layer RPG bevel chrome draws cleanly with no outer frame artifact.
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
  ImGui::PushStyleColor(ImGuiCol_PopupBg, IM_COL32(0, 0, 0, 0));

  if (ImGui::BeginTooltip()) {
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(std::ceil(cachedLayout_.width),
                        std::ceil(cachedLayout_.height)));
    const TooltipPaintContext paintCtx{
        .brush = params.brush,
        .rawItemId = params.brush ? uint16_t{0} : params.rawItemId,
        .spriteManager = params.spriteManager,
        .clientData = params.clientData,
        .uiAnimationMode = params.uiAnimationMode,
        .elapsedMs = params.elapsedMs,
        .tooltipShownElapsedMs = shownElapsedMs(params.nowSeconds),
        .isLightTheme = isLightTheme,
        .dpiScale = dpiScale,
    };
    renderTooltipLayout(ImGui::GetWindowDrawList(), origin, cachedCard_,
                        cachedLayout_, paintCtx);
    ImGui::EndTooltip();
  }

  ImGui::PopStyleColor(1);
  ImGui::PopStyleVar(3);
}

} // namespace MapEditor::UI
