#pragma once

#include "Services/AppSettings.h"
#include "UI/Widgets/PaletteToolbar.h"
#include "UI/Widgets/PaletteTooltipCard.h"
#include "UI/Windows/Palettes/IHardcodedPalette.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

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
    std::string lowerName;
  };

  void rebuildSourceIfNeeded(const HardcodedPaletteContext &ctx);
  void drainPendingSpriteChecks(IO::ISpriteSource *spriteSource,
                                double budgetMs = 2.0);
  void rebuildFiltered(const Services::AppSettings &settings);

  char filterBuffer_[128] = {};
  bool filterDirty_ = true;
  bool hideEmptyItems_ = true;
  size_t emptyPlaceholderCount_ = 0;
  Services::PaletteSortKey lastSortKey_ = Services::PaletteSortKey::Default;
  Services::PaletteSortDirection lastSortDir_ =
      Services::PaletteSortDirection::Ascending;
  Services::AppSettings fallbackSettings_{};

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
