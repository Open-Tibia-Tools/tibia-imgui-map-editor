#pragma once

#include "Services/AppSettings.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "UI/Widgets/PaletteTooltipCard.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>

namespace MapEditor {

namespace Domain::Tileset {
class Tileset;
}

namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace Brushes {
class BrushController;
class BrushRegistry;
class IBrush;
} // namespace Brushes

namespace UI::Utils {
struct ResolvedBrushPreview;
}

namespace UI {

struct TilesetGridRenderContext {
  const PaletteGridModel *model = nullptr;
  const Domain::Tileset::Tileset *currentTileset = nullptr;
  const Brushes::BrushRegistry *brushRegistry = nullptr;
  const Services::ClientDataService *clientData = nullptr;
  const Services::TechnicalItemRegistry *technicalItems = nullptr;
  Services::SpriteManager *spriteManager = nullptr;
  const Brushes::BrushController *brushController = nullptr;
  const Services::AppSettings *settings = nullptr;
  const Brushes::IBrush *selectedBrush = nullptr;
  const std::set<int> *selectedIndices = nullptr;
  bool allowDragDrop = false;
};

struct TilesetGridReorderMove {
  size_t sourceIndex = 0;
  size_t targetIndex = 0;
};

struct TilesetGridInteraction {
  std::optional<TilesetGridReorderMove> reorderMove{};
  const PaletteDisplayEntry *doubleClickedEntry = nullptr;
  const PaletteDisplayEntry *clickedEntry = nullptr;
  int clickedFlatIndex = -1;
  bool clickedWasSelected = false;
  bool ctrlHeld = false;
  bool shiftHeld = false;
};

/**
 * Renders clipped grid/list palette runs, section collapse headers, drag-drop
 * payloads, jump-pulse/scroll-to-target effects, and delayed hover tooltips.
 * Returns frame interactions without mutating tileset or model state.
 */
class TilesetGridCellRenderer {
public:
  void resetTooltip() noexcept;
  void resetHoverAndTooltip() noexcept;
  void onListRebuilt() noexcept;
  void clearSessionPointers() noexcept;

  void requestScrollTo(const std::string &brushName);
  void requestScrollTo(const Brushes::IBrush *brush);
  void requestPulse(const std::string &brushName);
  void requestPulse(const Brushes::IBrush *brush);

  [[nodiscard]] TilesetGridInteraction
  render(const TilesetGridRenderContext &ctx);

private:
  void renderGridRun(const TilesetGridRenderContext &ctx,
                     const PaletteDisplayRun &run, size_t runIdx,
                     size_t flatOffset, const PaletteSlotColors &slotColors,
                     const PaletteDisplayEntry *&hoveredEntryOut,
                     TilesetGridInteraction &interactionOut);
  void renderListRun(const TilesetGridRenderContext &ctx,
                     const PaletteDisplayRun &run, size_t runIdx,
                     size_t flatOffset, const PaletteSlotColors &slotColors,
                     const PaletteDisplayEntry *&hoveredEntryOut,
                     TilesetGridInteraction &interactionOut);
  struct EntryInteractionState {
    bool isSelected = false;
    bool isHovered = false;
    bool isClicked = false;
  };

  void handleEntryInteractions(const TilesetGridRenderContext &ctx,
                               const PaletteDisplayEntry &entry, int flatIndex,
                               const EntryInteractionState &state,
                               TilesetGridInteraction &interactionOut);
  void handleScrollToTarget(const PaletteDisplayRun &run, int columns,
                            float rowStride);
  [[nodiscard]] bool
  shouldAutoExpandSection(const PaletteDisplayRun &run) const noexcept;
  void renderTooltipIfVisible(const TilesetGridRenderContext &ctx,
                              const PaletteSlotColors &slotColors,
                              const PaletteDisplayEntry *hoveredEntry,
                              bool wheelScrolled);

  [[nodiscard]] Utils::ResolvedBrushPreview
  getBrushPreview(const TilesetGridRenderContext &ctx,
                  const Brushes::IBrush *brush, bool isHovered) const;
  [[nodiscard]] std::pair<bool, float>
  computePulseState(const Brushes::IBrush *brush);

  static constexpr float PULSE_DURATION = 2.0f;

  PaletteTooltipCard tooltipCard_;
  std::unordered_map<size_t, bool> collapsedSections_;
  const Brushes::IBrush *lastHoveredBrush_ = nullptr;
  const Brushes::IBrush *scrollToBrush_ = nullptr;
  const Brushes::IBrush *pulseBrush_ = nullptr;
  std::string scrollToBrushName_;
  std::string pulseBrushName_;
  float pulseStartTime_ = -1.0f;
  int64_t uiAnimElapsedMs_ = 0;
};

} // namespace UI
} // namespace MapEditor
