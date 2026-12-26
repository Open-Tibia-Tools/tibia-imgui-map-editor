#pragma once

#include "Domain/Palette/Palette.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Widgets/TilesetGridWidget.h"
#include "UI/Windows/Palettes/IHardcodedPalette.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor {

namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
struct AppSettings;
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

/**
 * Unified dockable PaletteWindow (Redux 1:1 + native ImGui docking).
 * Each instance has a stable ImGui ID (`###PaletteWindow_<id>`) and a top
 * palette switcher combo covering all dynamic XML palettes and all active
 * hardcoded palettes (All items, All brushes, House, Waypoint, Zone, Town).
 */
class PaletteWindow {
public:
  explicit PaletteWindow(uint32_t instanceId,
                         const std::string &initialPalette = "");
  ~PaletteWindow();

  void initialize(Services::ClientDataService *clientData,
                  Services::SpriteManager *spriteManager,
                  Brushes::BrushController *brushController,
                  Domain::Tileset::TilesetRegistry &tilesetRegistry,
                  Domain::Palette::PaletteRegistry &paletteRegistry,
                  Services::AppSettings *appSettings = nullptr,
                  Brushes::BrushRegistry *brushRegistry = nullptr);

  void setBrushRegistry(Brushes::BrushRegistry *brushRegistry);
  void setModeCoordinator(Core::ICanvasModeService *modeCoordinator);
  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *techItems);
  void setHardcodedContext(const HardcodedPaletteContext &ctx);
  void setOnSettingsChanged(std::function<void()> callback);
  void setOnJumpToBrush(BrushJumpCallback callback);
  void setCrossPaletteBrushes(std::span<const PaletteCrossBrushEntry> brushes,
                              uint64_t version);
  void clearSessionPointers();
  void notifyMapSessionChanged();
  void saveInactiveHardcodedStates(Domain::MapBrushSessionState &out) const;
  void saveActiveHardcodedState(Domain::MapBrushSessionState &out) const;
  void saveMapSessionState(Domain::MapBrushSessionState &out) const;
  void restoreMapSessionState(const Domain::MapBrushSessionState &state,
                              const Domain::ChunkedMap *map);

  bool selectDynamicPalette(const std::string &paletteName);
  bool selectHardcodedPalette(std::string_view hardcodedId);
  bool selectPaletteByIdOrName(std::string_view nameOrId);
  void refreshDynamicTilesetList();

  [[nodiscard]] uint32_t getInstanceId() const noexcept { return instanceId_; }
  [[nodiscard]] std::string getActivePaletteId() const;
  [[nodiscard]] bool isShowingPalette(std::string_view nameOrId) const;
  [[nodiscard]] bool consumeWasFocused() noexcept;

  void jumpToBrush(const std::string &tilesetName,
                   const Brushes::IBrush *brush);
  void requestFocus() noexcept { focusRequested_ = true; }

  bool render();

  bool isVisible() const { return visible_; }
  void setVisible(bool v) { visible_ = v; }
  void toggleVisible() { visible_ = !visible_; }

  const std::string &getPaletteName() const { return activeDynamicName_; }

private:
  void renderPaletteSwitcher();
  void renderDynamicBody(bool useHorizontalLayout, float controlsPanelWidth);
  void renderHardcodedBody(IHardcodedPalette &hp, bool useHorizontalLayout,
                           float controlsPanelWidth);
  void renderHardcodedModals();
  void ensureValidSelection();
  void refreshTilesetList();
  void selectTileset(size_t index);
  void handleJumpToTileset(const std::string &tilesetName,
                           const std::string &brushName);
  void syncActiveBrushSelection();
  [[nodiscard]] IHardcodedPalette *findHardcoded(std::string_view id) const;
  [[nodiscard]] std::string currentWindowTitle() const;
  [[nodiscard]] Domain::Tileset::Tileset *getTilesetAt(size_t index) const;
  [[nodiscard]] std::string getTilesetDisplayLabel(size_t index) const;
  [[nodiscard]] std::optional<size_t>
  findTilesetIndexForBrush(const Brushes::IBrush *brush) const;

  uint32_t instanceId_ = 1;
  std::string initialSelection_;
  std::string activeDynamicName_;
  std::string activeHardcodedId_;
  Domain::Palette::Palette *palette_ = nullptr;
  bool visible_ = false;
  bool initialized_ = false;
  bool sessionUnbound_ = false;
  bool focusRequested_ = false;
  bool wasFocusedThisFrame_ = false;

  std::vector<std::string> tilesetNames_;
  int selectedTilesetIndex_ = 0;

  TilesetGridWidget gridWidget_;
  std::vector<std::unique_ptr<IHardcodedPalette>> hardcodedPalettes_;
  HardcodedPaletteContext hardcodedCtx_{};

  Services::ClientDataService *clientData_ = nullptr;
  Services::SpriteManager *spriteManager_ = nullptr;
  Brushes::BrushController *brushController_ = nullptr;
  Core::ICanvasModeService *modeCoordinator_ = nullptr;
  Brushes::BrushRegistry *brushRegistry_ = nullptr;
  const Services::TechnicalItemRegistry *technicalItems_ = nullptr;
  Services::AppSettings *appSettings_ = nullptr;
  Domain::Tileset::TilesetRegistry *tilesetRegistry_ = nullptr;
  Domain::Palette::PaletteRegistry *paletteRegistry_ = nullptr;
  const Brushes::IBrush *syncedActiveBrush_ = nullptr;
};

} // namespace UI
} // namespace MapEditor
