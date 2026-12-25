#pragma once

#include "Domain/Tileset/Tileset.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "Services/AppSettings.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "UI/Widgets/PaletteToolbar.h"
#include "UI/Widgets/PaletteTooltipCard.h"

#include <cstdint>
#include <functional>
#include <imgui.h>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace MapEditor {

namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace Core {
class ICanvasModeService;
}

namespace Brushes {
class BrushController;
class BrushRegistry;
class IBrush;
} // namespace Brushes

namespace UI::Utils {
struct ResolvedBrushPreview;
}

namespace UI {

using BrushSelectedCallback =
    std::function<void(uint32_t itemId, const std::string &brushName)>;

using BrushDoubleClickCallback = std::function<void(
    const std::string &tilesetName, const std::string &brushName)>;

using BrushJumpCallback = std::function<void(
    const std::string &paletteName, const std::string &tilesetName,
    const Brushes::IBrush *brush)>;

using TilesetModifiedCallback =
    std::function<void(const Domain::Tileset::Tileset &tileset)>;

/**
 * Reusable widget displaying a tileset's brush/item grid or list with
 * PaletteToolbar, Tibia-client-style sunken slots, dog-ear/decay indicators,
 * drag-drop XML reordering, cross-palette search, and rich hover tooltips.
 */
class TilesetGridWidget {
public:
  TilesetGridWidget();
  ~TilesetGridWidget();

  void initialize(Services::ClientDataService *clientData,
                  Services::SpriteManager *spriteManager,
                  Brushes::BrushController *brushController,
                  Domain::Tileset::TilesetRegistry &tilesetRegistry,
                  Services::AppSettings *appSettings = nullptr,
                  const Brushes::BrushRegistry *brushRegistry = nullptr);

  void bindStandaloneContext(
      Services::ClientDataService *clientData,
      Services::SpriteManager *spriteManager,
      Brushes::BrushController *brushController,
      Services::AppSettings *appSettings,
      const Brushes::BrushRegistry *brushRegistry,
      const Services::TechnicalItemRegistry *technicalItems);

  void setReadOnly(bool readOnly) noexcept { readOnly_ = readOnly; }
  void setLocalFilterAllPtr(const bool *ptr) noexcept {
    localFilterAll_ = ptr;
  }
  void bumpTilesetRevision() noexcept {
    ++tilesetRevision_;
    model_.markDirty();
  }

  void setBrushRegistry(const Brushes::BrushRegistry *brushRegistry);
  void setModeCoordinator(Core::ICanvasModeService *modeCoordinator) noexcept {
    modeCoordinator_ = modeCoordinator;
  }
  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *technicalItems);
  void setCurrentPaletteName(std::string paletteName);
  void setCrossPaletteBrushes(std::span<const PaletteCrossBrushEntry> brushes,
                              uint64_t version);
  void setOnSettingsChanged(std::function<void()> callback) {
    onSettingsChanged_ = std::move(callback);
  }
  void setOnJumpToBrush(BrushJumpCallback callback) {
    onJumpToBrush_ = std::move(callback);
  }
  void setOnBrushSelected(BrushSelectedCallback callback) {
    onBrushSelected_ = std::move(callback);
  }
  void setOnBrushDoubleClicked(BrushDoubleClickCallback callback) {
    onBrushDoubleClicked_ = std::move(callback);
  }
  void setOnTilesetModified(TilesetModifiedCallback cb) {
    onTilesetModified_ = std::move(cb);
  }

  void setTileset(Domain::Tileset::Tileset *tileset);
  void clearSessionPointers();

  void render();
  void renderControlsOnly(bool vertical = true);
  PaletteToolbarResult
  renderControlsWithOptions(const PaletteToolbarOptions &options,
                            const char *idScope = "PaletteToolbar");
  void renderGridOnly();

  [[nodiscard]] float getIconSize() const;
  [[nodiscard]] const std::string &getTilesetName() const {
    return tilesetName_;
  }
  [[nodiscard]] bool hasActiveFilter() const noexcept;
  [[nodiscard]] bool isGlobalFilterActive() const noexcept;

  void clearFilter();
  void focusSearch() noexcept { toolbar_.requestFocusSearch(); }

  void selectBrush(const std::string &brushName, bool scrollTo = true,
                   bool pulse = false);
  void selectBrush(const Brushes::IBrush *brush, bool scrollTo = true,
                   bool pulse = false);

private:
  Services::AppSettings &effectiveSettings() noexcept;
  const Services::AppSettings &effectiveSettings() const noexcept;
  PaletteGridInputs buildModelInputs() const noexcept;
  void renderBrushGrid();
  void renderGridRun(const PaletteDisplayRun &run, size_t runIdx,
                     size_t flatOffset, const PaletteSlotColors &slotColors,
                     const Services::AppSettings &settings,
                     const PaletteDisplayEntry *&hoveredEntryOut);
  void renderListRun(const PaletteDisplayRun &run, size_t runIdx,
                     size_t flatOffset, const PaletteSlotColors &slotColors,
                     const Services::AppSettings &settings,
                     const PaletteDisplayEntry *&hoveredEntryOut);
  void handleEntryInteractions(const PaletteDisplayEntry &entry, int flatIndex,
                               bool allowDragDrop, bool isSelected,
                               bool isHovered, bool isClicked);
  void activateBrush(const Brushes::IBrush *brush);
  void jumpToEntry(const PaletteDisplayEntry &entry);
  void syncActiveBrushSelection();
  void resolvePendingSelection();
  void handleScrollToTarget(const PaletteDisplayRun &run, int columns,
                            float rowStride);

  [[nodiscard]] Utils::ResolvedBrushPreview
  getBrushPreview(const Brushes::IBrush *brush, bool isHovered = false) const;

  // Returns {isPulsing, pulseAlpha in [0..1]}. Clears pulse when expired.
  std::pair<bool, float> computePulseState(const Brushes::IBrush *brush);

  // Services (non-owning)
  Services::ClientDataService *clientData_ = nullptr;
  Services::SpriteManager *spriteManager_ = nullptr;
  Brushes::BrushController *brushController_ = nullptr;
  Core::ICanvasModeService *modeCoordinator_ = nullptr;
  const Brushes::BrushRegistry *brushRegistry_ = nullptr;
  const Services::TechnicalItemRegistry *technicalItems_ = nullptr;
  Domain::Tileset::Tileset *currentTileset_ = nullptr;
  Services::AppSettings *appSettings_ = nullptr;
  Services::AppSettings fallbackSettings_{};

  std::string currentPaletteName_;
  std::string tilesetName_;
  char filterBuffer_[128] = "";
  uint64_t tilesetRevision_ = 0;
  bool readOnly_ = false;
  const bool *localFilterAll_ = nullptr;

  // Cross-palette shared view (non-owning view into PaletteWindowManager)
  std::span<const PaletteCrossBrushEntry> crossPaletteBrushes_{};
  uint64_t crossPaletteVersion_ = 0;

  // View model, toolbar & tooltip card
  PaletteGridModel model_;
  PaletteToolbar toolbar_;
  PaletteTooltipCard tooltipCard_;

  // Selection & jump-pulse state
  const Brushes::IBrush *selectedBrush_ = nullptr;
  const Brushes::IBrush *pendingSelectBrush_ = nullptr;
  const Brushes::IBrush *scrollToBrush_ = nullptr;
  const Brushes::IBrush *pulseBrush_ = nullptr;
  std::string pendingSelectBrushName_;
  std::string scrollToBrushName_;
  std::string pulseBrushName_;
  float pulseStartTime_ = -1.0f;
  static constexpr float PULSE_DURATION = 2.0f;

  // Multi-selection state (single-tileset mode)
  std::set<int> selectedIndices_;
  int lastClickedIndex_ = -1;

  // Collapsed sections state (key = original entry index of separator)
  std::unordered_map<size_t, bool> collapsedSections_;

  // Callbacks
  std::function<void()> onSettingsChanged_;
  BrushJumpCallback onJumpToBrush_;
  BrushSelectedCallback onBrushSelected_;
  BrushDoubleClickCallback onBrushDoubleClicked_;
  TilesetModifiedCallback onTilesetModified_;

  const Brushes::IBrush *syncedActiveBrush_ = nullptr;
  mutable const Brushes::IBrush *lastHoveredBrush_ = nullptr;
  mutable int64_t uiAnimElapsedMs_ = 0;
};

} // namespace UI
} // namespace MapEditor
