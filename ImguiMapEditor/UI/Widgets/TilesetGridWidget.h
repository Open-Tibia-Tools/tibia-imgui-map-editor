#pragma once

#include "Domain/Tileset/Tileset.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "Services/AppSettings.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Widgets/PaletteToolbar.h"
#include "UI/Widgets/TilesetGridCellRenderer.h"

#include <array>
#include <cstdint>
#include <functional>
#include <imgui.h>
#include <set>
#include <span>
#include <string>
#include <string_view>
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

namespace UI {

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

  void initialize(const Services::ClientDataService *clientData,
                  Services::SpriteManager *spriteManager,
                  Brushes::BrushController *brushController,
                  Domain::Tileset::TilesetRegistry &tilesetRegistry,
                  Services::AppSettings *appSettings = nullptr,
                  const Brushes::BrushRegistry *brushRegistry = nullptr);

  void bindStandaloneContext(
      const Services::ClientDataService *clientData,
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

  [[nodiscard]] const std::string &getTilesetName() const {
    return tilesetName_;
  }
  [[nodiscard]] bool hasActiveFilter() const noexcept;
  [[nodiscard]] bool isGlobalFilterActive() const noexcept;

  void clearFilter();

  void selectBrush(const std::string &brushName, bool scrollTo = true,
                   bool pulse = false);
  void selectBrush(const Brushes::IBrush *brush, bool scrollTo = true,
                   bool pulse = false);

private:
  Services::AppSettings &effectiveSettings() noexcept;
  const Services::AppSettings &effectiveSettings() const noexcept;
  PaletteGridInputs buildModelInputs() const noexcept;
  void renderBrushGrid();
  void applyInteraction(const TilesetGridInteraction &interaction);
  void activateBrush(const Brushes::IBrush *brush);
  void jumpToEntry(const PaletteDisplayEntry &entry);
  void syncActiveBrushSelection();
  void resolvePendingSelection();

  // Services (non-owning)
  const Services::ClientDataService *clientData_ = nullptr;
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
  std::array<char, 128> filterBuffer_{};
  uint64_t tilesetRevision_ = 0;
  bool readOnly_ = false;
  const bool *localFilterAll_ = nullptr;

  // Cross-palette shared view (non-owning view into PaletteWindowManager)
  std::span<const PaletteCrossBrushEntry> crossPaletteBrushes_{};
  uint64_t crossPaletteVersion_ = 0;

  // View model, toolbar & cell renderer
  PaletteGridModel model_;
  PaletteToolbar toolbar_;
  TilesetGridCellRenderer cellRenderer_;

  // Selection state
  const Brushes::IBrush *selectedBrush_ = nullptr;
  const Brushes::IBrush *pendingSelectBrush_ = nullptr;
  std::string pendingSelectBrushName_;

  // Multi-selection state (single-tileset mode)
  std::set<int> selectedIndices_;
  int lastClickedIndex_ = -1;

  // Callbacks
  std::function<void()> onSettingsChanged_;
  BrushJumpCallback onJumpToBrush_;
  BrushDoubleClickCallback onBrushDoubleClicked_;
  TilesetModifiedCallback onTilesetModified_;

  const Brushes::IBrush *syncedActiveBrush_ = nullptr;
};

} // namespace UI
} // namespace MapEditor
