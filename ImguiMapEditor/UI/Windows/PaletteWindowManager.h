#pragma once

#include "UI/Helpers/PaletteGridModel.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor {

namespace Domain {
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
struct AppSettings;
} // namespace Services

namespace Brushes {
class BrushController;
class BrushRegistry;
class IBrush;
} // namespace Brushes

namespace UI {

class PaletteWindow;

/**
 * Manages all palette windows, shared cross-palette search index, global
 * settings persistence, and cross-palette jump-to-brush navigation.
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
                  const Brushes::BrushRegistry *brushRegistry = nullptr);

  void setAppSettings(Services::AppSettings *appSettings,
                      std::function<void()> onSettingsChanged = {});
  void setBrushRegistry(const Brushes::BrushRegistry *brushRegistry);
  void persistSettings() const;
  void unbindSession();

  void openPaletteWindow(const std::string &paletteName);
  void togglePaletteWindow(const std::string &paletteName);
  bool isPaletteWindowVisible(const std::string &paletteName) const;

  void jumpToBrush(const std::string &paletteName,
                   const std::string &tilesetName,
                   const Brushes::IBrush *brush);

  void renderAllWindows();

  void saveState();
  void restoreState();

private:
  struct PendingJump {
    std::string paletteName;
    std::string tilesetName;
    const Brushes::IBrush *brush = nullptr;
  };

  void createPaletteWindow(const std::string &paletteName);
  void configureWindow(PaletteWindow &window);
  void rebuildCrossPaletteIndex();
  void executeJumpToBrush(const std::string &paletteName,
                          const std::string &tilesetName,
                          const Brushes::IBrush *brush);

  // Services (non-owning)
  Services::ClientDataService *clientData_ = nullptr;
  Services::SpriteManager *spriteManager_ = nullptr;
  Brushes::BrushController *brushController_ = nullptr;
  const Brushes::BrushRegistry *brushRegistry_ = nullptr;
  Services::AppSettings *appSettings_ = nullptr;
  std::function<void()> onSettingsChanged_;
  Domain::Tileset::TilesetRegistry *tilesetRegistry_ = nullptr;
  Domain::Palette::PaletteRegistry *paletteRegistry_ = nullptr;

  // Shared cross-palette brush index for "Filter all" mode
  std::vector<PaletteCrossBrushEntry> crossPaletteBrushes_;
  uint64_t crossPaletteVersion_ = 0;

  bool renderingWindows_ = false;
  std::optional<PendingJump> pendingJump_;

  // Palette windows (one per palette, created on demand)
  std::map<std::string, std::unique_ptr<PaletteWindow>> paletteWindows_;
};

} // namespace UI
} // namespace MapEditor
