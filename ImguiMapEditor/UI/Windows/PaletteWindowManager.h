#pragma once

#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Windows/Palettes/IHardcodedPalette.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
struct MapBrushSessionState;
struct Position;
namespace History {
class HistoryManager;
}
namespace Tileset {
class TilesetRegistry;
}
namespace Palette {
class PaletteRegistry;
}
} // namespace Domain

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

class PaletteWindow;

/**
 * Manages dockable multi-instance PaletteWindow instances (Redux 1:1 MRU
 * switching + native ImGui docking), shared cross-palette search index,
 * hardcoded palette availability, and session state persistence.
 */
class PaletteWindowManager {
public:
  PaletteWindowManager();
  ~PaletteWindowManager();

  void initialize(Services::ClientDataService *clientData,
                  Services::SpriteManager *spriteManager,
                  Brushes::BrushController *brushController,
                  Domain::Tileset::TilesetRegistry &tilesetRegistry,
                  Domain::Palette::PaletteRegistry &paletteRegistry,
                  Services::AppSettings *appSettings = nullptr,
                  Brushes::BrushRegistry *brushRegistry = nullptr);

  void setAppSettings(Services::AppSettings *appSettings,
                      std::function<void()> onSettingsChanged = {});
  void setBrushRegistry(Brushes::BrushRegistry *brushRegistry);
  void setModeCoordinator(Core::ICanvasModeService *modeCoordinator);
  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *techItems);
  void setZonePanelRegistry(ZonePanelRegistry *zonePanels);
  void setMapSession(Domain::ChunkedMap *map,
                     Domain::History::HistoryManager *history);
  void saveMapSessionState(Domain::MapBrushSessionState &out) const;
  void restoreMapSessionState(const Domain::MapBrushSessionState &state);
  void setNavigationCallback(std::function<void(const Domain::Position &)> cb);
  void setActiveHouseChangedCallback(std::function<void(uint32_t)> cb);
  void setActiveZoneChangedCallback(std::function<void(uint16_t)> cb);
  void setMapModifiedCallback(std::function<void()> cb);
  void setInvalidateMapRenderCallback(std::function<void()> cb);
  void setNotifyCallback(std::function<void(int, const std::string &)> cb);
  void persistSettings() const;
  void refreshAfterCatalogMutation();
  void unbindSession();

  uint32_t createNewPaletteWindow(std::string_view initialPalette = "");
  void showOrFocusPalette(std::string_view paletteNameOrId);
  void toggleShowPalettes();
  [[nodiscard]] bool arePalettesVisible() const;
  [[nodiscard]] size_t getWindowCount() const noexcept {
    return windows_.size();
  }
  [[nodiscard]] uint32_t getActiveWindowId() const noexcept {
    return activeWindowId_;
  }
  [[nodiscard]] bool
  isHardcodedPaletteAvailable(std::string_view hardcodedId) const noexcept;

  // Backward-compatible helpers
  void togglePaletteWindow(const std::string &paletteName);
  [[nodiscard]] bool
  isPaletteWindowVisible(const std::string &paletteName) const;

  void jumpToBrush(const std::string &paletteName,
                   const std::string &tilesetName,
                   const Brushes::IBrush *brush);

  void renderAllWindows();

  void saveState();
  void restoreState();

private:
  friend struct PaletteWindowManagerTestAccess;

  struct PendingJump {
    std::string paletteName;
    std::string tilesetName;
    const Brushes::IBrush *brush = nullptr;
  };

  PaletteWindow *createWindowInternal(std::string_view initialPalette);
  PaletteWindow *findWindowById(uint32_t id) const;
  PaletteWindow *findVisibleShowing(std::string_view paletteNameOrId) const;
  HardcodedPaletteContext buildHardcodedContext() const;
  void configureWindow(PaletteWindow &window);
  void pushContextToWindows();
  void rebuildCrossPaletteIndex();
  void executeJumpToBrush(const std::string &paletteName,
                          const std::string &tilesetName,
                          const Brushes::IBrush *brush);

  Services::ClientDataService *clientData_ = nullptr;
  Services::SpriteManager *spriteManager_ = nullptr;
  Brushes::BrushController *brushController_ = nullptr;
  Core::ICanvasModeService *modeCoordinator_ = nullptr;
  Brushes::BrushRegistry *brushRegistry_ = nullptr;
  const Services::TechnicalItemRegistry *technicalItems_ = nullptr;
  ZonePanelRegistry *zonePanelRegistry_ = nullptr;
  Services::AppSettings *appSettings_ = nullptr;
  Domain::ChunkedMap *map_ = nullptr;
  Domain::History::HistoryManager *history_ = nullptr;
  std::function<void()> onSettingsChanged_;
  std::function<void(const Domain::Position &)> onNavigateToPosition_;
  std::function<void(uint32_t)> onActiveHouseChanged_;
  std::function<void(uint16_t)> onActiveZoneChanged_;
  std::function<void()> onMapModified_;
  std::function<void()> onInvalidateMapRender_;
  std::function<void(int, const std::string &)> onNotify_;
  Domain::Tileset::TilesetRegistry *tilesetRegistry_ = nullptr;
  Domain::Palette::PaletteRegistry *paletteRegistry_ = nullptr;

  std::vector<PaletteCrossBrushEntry> crossPaletteBrushes_;
  std::unordered_set<const Brushes::IBrush *> assignedTilesetBrushes_;
  uint64_t crossPaletteVersion_ = 0;

  bool renderingWindows_ = false;
  bool stateRestored_ = false;
  bool sessionUnbound_ = false;
  uint32_t nextWindowId_ = 1;
  uint32_t activeWindowId_ = 1;
  std::optional<PendingJump> pendingJump_;

  std::vector<std::unique_ptr<PaletteWindow>> windows_;
};

} // namespace UI
} // namespace MapEditor
