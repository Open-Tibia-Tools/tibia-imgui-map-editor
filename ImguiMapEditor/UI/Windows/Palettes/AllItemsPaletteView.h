#pragma once

#include "Services/AppSettings.h"
#include "UI/Widgets/PaletteToolbar.h"
#include "UI/Widgets/PaletteTooltipCard.h"
#include "UI/Windows/Palettes/IHardcodedPalette.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct ImDrawList;

namespace MapEditor::Domain {
class ItemDefinition;
using ItemType = ItemDefinition;
} // namespace MapEditor::Domain

namespace MapEditor::IO {
class ISpriteSource;
} // namespace MapEditor::IO

namespace MapEditor::Services {
class TechnicalItemRegistry;
} // namespace MapEditor::Services

namespace MapEditor::Brushes {
class BrushRegistry;
} // namespace MapEditor::Brushes

namespace MapEditor::UI {

struct PaletteSlotColors;

/**
 * Hardcoded "All items" palette browsing every valid item definition via
 * RawBrush with cached filtering, Grid/List views, technical item badges, and
 * rich hover tooltips.
 */
class AllItemsPaletteView final : public IHardcodedPalette {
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

private:
  friend struct AllItemsPaletteViewTestAccess;

  struct ItemEntry {
    uint16_t serverId = 0;
    uint32_t clientId = 0;
    bool hasDecay = false;
    bool isEmptyPlaceholder = false;
    bool needsSpriteCheck = false;
    const Domain::ItemType *type = nullptr;
    std::string displayName;
    std::string listDisplayName;
    std::string lowerName;
    std::string lowerSortName;
  };

  [[nodiscard]] bool
  effectiveHideEmpty(const Services::AppSettings &settings) const noexcept;
  [[nodiscard]] bool
  effectiveHideEmpty(const HardcodedPaletteContext &ctx) const noexcept;
  void rebuildSourceIfNeeded(const HardcodedPaletteContext &ctx);
  void drainPendingSpriteChecks(IO::ISpriteSource *spriteSource,
                                double budgetMs = 2.0);
  void rebuildFiltered(const Services::AppSettings &settings);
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
  size_t emptyPlaceholderCount_ = 0;
  Services::PaletteSortKey lastSortKey_ = Services::PaletteSortKey::Default;
  Services::PaletteSortDirection lastSortDir_ =
      Services::PaletteSortDirection::Ascending;

  const Services::ClientDataService *cachedClientData_ = nullptr;
  size_t cachedItemCount_ = 0;
  const IO::ISpriteSource *cachedSpriteSource_ = nullptr;
  const Services::TechnicalItemRegistry *cachedTechnicalItems_ = nullptr;
  uint64_t cachedTechnicalVersion_ = 0;
  const Brushes::BrushRegistry *cachedBrushRegistry_ = nullptr;
  uint64_t cachedNamedEpoch_ = 0;
  uint64_t sourceRebuildCount_ = 0;

  std::vector<ItemEntry> allItems_;
  std::vector<size_t> filteredIndices_;
  std::vector<size_t> pendingSpriteChecks_;
  size_t pendingSpriteCheckCursor_ = 0;
  std::unordered_map<uint32_t, bool> spriteVisibleCache_;

  PaletteToolbar toolbar_;
  PaletteTooltipCard tooltipCard_;
  int64_t uiAnimElapsedMs_ = 0;
};

} // namespace MapEditor::UI
