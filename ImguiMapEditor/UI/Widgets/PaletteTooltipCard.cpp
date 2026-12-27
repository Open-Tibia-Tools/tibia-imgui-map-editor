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

namespace SC = SemanticColors;

constexpr float kMetricEpsilon = 1e-3f;
constexpr float kBannerPadX = 7.0f;
constexpr float kBannerPadY = 4.0f;
constexpr float kBannerLineGap = 2.0f;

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

struct BannerTierColors {
  ImVec4 bg{};
  ImVec4 border{};
  ImVec4 fg{};
};

[[nodiscard]] BannerTierColors resolveBannerTierColors(int scorePct) {
  if (scorePct >= 85) {
    const ImVec4 fg = SC::SuccessText();
    return {SC::BadgeBg(SC::SAVED), ImVec4(fg.x, fg.y, fg.z, 0.55f), fg};
  }
  if (scorePct >= 70) {
    const ImVec4 fg = SC::InfoText();
    return {SC::BadgeBg(SC::INFO), ImVec4(fg.x, fg.y, fg.z, 0.55f), fg};
  }
  if (scorePct >= 50) {
    const ImVec4 fg = SC::WarningText();
    return {SC::BadgeBg(SC::WARNING), ImVec4(fg.x, fg.y, fg.z, 0.55f), fg};
  }
  return {SC::FieldTint(SC::MUTED, 0.10f),
          ImGui::GetStyleColorVec4(ImGuiCol_Border), SC::BadgeMutedText()};
}

struct BannerMetrics {
  bool active = false;
  ImVec2 primarySize{};
  ImVec2 secondarySize{};
  float dividerY = 0.0f;
  float boxY = 0.0f;
  float boxH = 0.0f;
  float cardW = 0.0f;
  float cardH = 0.0f;
};

[[nodiscard]] BannerMetrics measureFooterBanner(
    const TooltipCardLayout &baseLayout, const TooltipFooterBanner &banner) {
  BannerMetrics m{};
  m.cardW = std::ceil(baseLayout.width);
  m.cardH = std::ceil(baseLayout.height);

  const bool hasPrimary = !banner.primary_line.empty();
  const bool hasSecondary = !banner.secondary_line.empty();
  if (!banner.visible || (!hasPrimary && !hasSecondary)) {
    return m;
  }

  if (hasPrimary) {
    Typography::ScopedFont f1(Typography::Role::Small,
                              Typography::Weight::Bold);
    m.primarySize = ImGui::CalcTextSize(
        banner.primary_line.data(),
        banner.primary_line.data() + banner.primary_line.size());
  }
  if (hasSecondary) {
    Typography::ScopedFont f2(Typography::Role::Small);
    m.secondarySize = ImGui::CalcTextSize(
        banner.secondary_line.data(),
        banner.secondary_line.data() + banner.secondary_line.size());
  }

  const float pad = baseLayout.padding;
  const float uiScale = std::max(0.5f, baseLayout.scale.uiScale);
  const float textW = std::max(m.primarySize.x, m.secondarySize.x);
  const float textH = (hasPrimary ? m.primarySize.y : 0.0f) +
                      ((hasPrimary && hasSecondary) ? kBannerLineGap : 0.0f) +
                      (hasSecondary ? m.secondarySize.y : 0.0f);
  const float minCardW = std::ceil(pad * 2.0f + textW + kBannerPadX * 2.0f);
  const float dividerGap = std::round(6.0f * uiScale);

  m.active = true;
  m.dividerY = std::max(m.cardH - std::floor(pad * 0.4f), baseLayout.dividerY);
  m.boxY = m.dividerY + dividerGap;
  m.boxH = std::ceil(textH + kBannerPadY * 2.0f);
  m.cardW = std::max(m.cardW, minCardW);
  m.cardH = std::ceil(m.boxY + m.boxH + pad);
  return m;
}

void drawFooterBanner(ImDrawList *dl, const ImVec2 &origin, float pad,
                      const BannerMetrics &m,
                      const TooltipFooterBanner &banner, bool isLightTheme) {
  if (!dl || !m.active) {
    return;
  }

  const float x0 = std::floor(origin.x);
  const float y0 = std::floor(origin.y);
  const TooltipPaintPalette palette = resolveTooltipPaintPalette(isLightTheme);

  const float gx0 = std::floor(x0 + pad);
  const float gx1 = std::floor(x0 + m.cardW - pad);
  const float gy = std::floor(y0 + m.dividerY);
  if (gx1 > gx0) {
    dl->AddRectFilled({gx0, gy - 1.0f}, {gx1, gy}, palette.dividerDark, 0.0f);
    dl->AddRectFilled({gx0, gy}, {gx1, gy + 1.0f}, palette.dividerLight, 0.0f);
  }

  const ImVec2 pMin(gx0, std::floor(y0 + m.boxY));
  const ImVec2 pMax(gx1, std::floor(y0 + m.boxY + m.boxH));
  if (pMax.x <= pMin.x + 2.0f || pMax.y <= pMin.y + 2.0f) {
    return;
  }

  const BannerTierColors tier = resolveBannerTierColors(banner.score_pct);
  dl->AddRectFilled(pMin, pMax, ImGui::ColorConvertFloat4ToU32(tier.bg), 2.0f);
  dl->AddRect(pMin, pMax, ImGui::ColorConvertFloat4ToU32(tier.border), 2.0f);

  dl->PushClipRect(ImVec2(pMin.x + 1.0f, pMin.y + 1.0f),
                   ImVec2(pMax.x - 1.0f, pMax.y - 1.0f), true);
  const float textX = std::floor(pMin.x + kBannerPadX);
  float textY = std::floor(pMin.y + kBannerPadY);

  if (!banner.primary_line.empty()) {
    Typography::ScopedFont f1(Typography::Role::Small,
                              Typography::Weight::Bold);
    dl->AddText(ImVec2(textX, textY), ImGui::ColorConvertFloat4ToU32(tier.fg),
                banner.primary_line.data(),
                banner.primary_line.data() + banner.primary_line.size());
    textY = std::floor(textY + m.primarySize.y + kBannerLineGap);
  }
  if (!banner.secondary_line.empty()) {
    Typography::ScopedFont f2(Typography::Role::Small);
    dl->AddText(ImVec2(textX, textY),
                ImGui::ColorConvertFloat4ToU32(SC::BadgeMutedText()),
                banner.secondary_line.data(),
                banner.secondary_line.data() + banner.secondary_line.size());
  }
  dl->PopClipRect();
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

  const BannerMetrics bannerMetrics =
      measureFooterBanner(cachedLayout_, params.footer_banner);

  // Dear ImGui v1.93.1 tooltips use PopupBorderSize (not WindowBorderSize),
  // WindowRounding, WindowPadding, and PopupBg. Zero them out so our custom
  // 3-layer RPG bevel chrome draws cleanly with no outer frame artifact.
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
  ImGui::PushStyleColor(ImGuiCol_PopupBg, IM_COL32(0, 0, 0, 0));

  if (ImGui::BeginTooltip()) {
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(bannerMetrics.cardW, bannerMetrics.cardH));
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
    ImDrawList *dl = ImGui::GetWindowDrawList();
    if (bannerMetrics.active) {
      TooltipCardLayout unifiedLayout = cachedLayout_;
      unifiedLayout.width = bannerMetrics.cardW;
      unifiedLayout.height = bannerMetrics.cardH;
      if (!cachedCard_.twoColumn && unifiedLayout.leftDivider.has_value()) {
        unifiedLayout.leftDivider->w =
            std::max(unifiedLayout.leftDivider->w,
                     bannerMetrics.cardW - unifiedLayout.padding * 2.0f);
      }
      renderTooltipLayout(dl, origin, cachedCard_, unifiedLayout, paintCtx);
      drawFooterBanner(dl, origin, unifiedLayout.padding, bannerMetrics,
                       params.footer_banner, isLightTheme);
    } else {
      renderTooltipLayout(dl, origin, cachedCard_, cachedLayout_, paintCtx);
    }
    ImGui::EndTooltip();
  }

  ImGui::PopStyleColor(1);
  ImGui::PopStyleVar(3);
}

} // namespace MapEditor::UI
