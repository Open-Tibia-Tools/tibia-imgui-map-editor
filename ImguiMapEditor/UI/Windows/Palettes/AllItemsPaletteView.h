#pragma once

#include "Services/AppSettings.h"
#include "UI/Helpers/AllItemsCatalogCache.h"
#include "UI/Widgets/PaletteToolbar.h"
#include "UI/Widgets/PaletteTooltipCard.h"
#include "UI/Windows/Palettes/IHardcodedPalette.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

struct ImDrawList;

namespace MapEditor::IO {
class ISpriteSource;
} // namespace MapEditor::IO

namespace MapEditor::UI {

struct PaletteSlotColors;

/**
 * Hardcoded "All items" palette browsing every valid item definition via
 * RawBrush with cached filtering, Grid/List views, technical item badges, and
 * rich hover tooltips.
 */
class AllItemsPaletteView final : public IHardcodedPalette,
                                  private AllItemsCatalogCache {
public:
  [[nodiscard]] std::string_view id() const noexcept override {
    return "all_items";
  }
  [[nodiscard]] std::string_view displayName() const noexcept override {
    return "All items";
  }
  [[nodiscard]] const char *icon() const noexcept override;

  void onSessionUnbound() override;
  void renderControls(const HardcodedPaletteContext &ctx,
                      bool horizontal) override;
  void renderBody(const HardcodedPaletteContext &ctx,
                  bool horizontal) override;
  bool jumpToBrush(const HardcodedPaletteContext &ctx,
                   const Brushes::IBrush *brush) override;

  [[nodiscard]] bool
  effectiveHideEmpty(const Services::AppSettings &settings) const noexcept;
  [[nodiscard]] bool
  effectiveHideEmpty(const HardcodedPaletteContext &ctx) const noexcept;
  [[nodiscard]] bool hasTransientShowEmptyOverride() const noexcept {
    return transientShowEmptyOverride_;
  }
  [[nodiscard]] std::optional<uint16_t>
  getPendingScrollServerId() const noexcept {
    return pendingScrollServerId_;
  }
  [[nodiscard]] bool isTooltipShown() const noexcept {
    return tooltipCard_.isShown();
  }
  [[nodiscard]] const AllItemsCatalogCache &catalogCache() const noexcept {
    return *this;
  }
  [[nodiscard]] std::span<const size_t> filteredIndices() const noexcept {
    return filteredIndices_;
  }

  void rebuildSourceIfNeeded(const HardcodedPaletteContext &ctx);
  void drainPendingSpriteChecks(IO::ISpriteSource *spriteSource,
                                double budgetMs = 2.0);
  void rebuildFiltered(const Services::AppSettings &settings);

private:
  void consumePendingScroll(int columns, float rowStride);
  void activateRawItem(const HardcodedPaletteContext &ctx, uint16_t serverId);
  void renderListView(const HardcodedPaletteContext &ctx,
                      const Services::AppSettings &settings,
                      const PaletteSlotColors &slotColors, uint16_t activeRawId,
                      int spacing, ImDrawList *dl,
                      const ItemEntry *&hoveredItem);
  void renderGridView(const HardcodedPaletteContext &ctx,
                      const Services::AppSettings &settings,
                      const PaletteSlotColors &slotColors, uint16_t activeRawId,
                      int spacing, ImDrawList *dl,
                      const ItemEntry *&hoveredItem);
  void renderHoverTooltip(const HardcodedPaletteContext &ctx,
                          const Services::AppSettings &settings,
                          const PaletteSlotColors &slotColors,
                          uint16_t hoveredServerId);

  char filterBuffer_[128] = {};
  bool filterDirty_ = true;
  bool transientShowEmptyOverride_ = false;
  bool lastEffectiveHideEmpty_ = true;
  std::optional<uint16_t> pendingScrollServerId_;
  Services::PaletteSortKey lastSortKey_ = Services::PaletteSortKey::Default;
  Services::PaletteSortDirection lastSortDir_ =
      Services::PaletteSortDirection::Ascending;

  std::vector<size_t> filteredIndices_;

  PaletteToolbar toolbar_;
  PaletteTooltipCard tooltipCard_;
  int64_t uiAnimElapsedMs_ = 0;
};

} // namespace MapEditor::UI
