#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_set>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
struct MapBrushSessionState;
struct Position;
namespace History {
class HistoryManager;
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
namespace UserFeedback {
class IFeedbackSink;
}
} // namespace Core

namespace Brushes {
class BrushController;
class BrushRegistry;
class IBrush;
} // namespace Brushes

namespace UI {

class ZonePanelRegistry;

struct HardcodedPaletteContext {
  Domain::ChunkedMap *map = nullptr;
  Domain::History::HistoryManager *history = nullptr;
  const Services::ClientDataService *clientData = nullptr;
  Services::SpriteManager *spriteManager = nullptr;
  Brushes::BrushController *brushController = nullptr;
  Core::ICanvasModeService *modeCoordinator = nullptr;
  Brushes::BrushRegistry *brushRegistry = nullptr;
  Services::AppSettings *appSettings = nullptr;
  const Services::TechnicalItemRegistry *technicalItems = nullptr;
  ZonePanelRegistry *zonePanelRegistry = nullptr;
  Core::UserFeedback::IFeedbackSink *feedbackSink = nullptr;
  const std::unordered_set<const Brushes::IBrush *> *assignedTilesetBrushes =
      nullptr;
  uint64_t assignedTilesetBrushesVersion = 0;
  std::function<void()> onSettingsChanged;
  std::function<void(const Domain::Position &)> onNavigateToPosition;
  std::function<void(uint32_t)> onActiveHouseChanged;
  std::function<void(uint16_t)> onActiveZoneChanged;
  std::function<void()> onMapModified;
  std::function<void()> onInvalidateMapRender;
};

class IHardcodedPalette {
public:
  virtual ~IHardcodedPalette() = default;

  [[nodiscard]] virtual std::string_view id() const noexcept = 0;
  [[nodiscard]] virtual std::string_view displayName() const noexcept = 0;
  [[nodiscard]] virtual const char *icon() const noexcept = 0;
  [[nodiscard]] virtual const char *shortcutHint() const noexcept { return ""; }
  [[nodiscard]] virtual bool
  isAvailable(const HardcodedPaletteContext & /*ctx*/) const noexcept {
    return true;
  }

  virtual void onActivated(const HardcodedPaletteContext & /*ctx*/) {}
  virtual void onSessionUnbound() {}
  virtual void onMapSessionChanged() {}
  virtual void
  saveMapSessionState(Domain::MapBrushSessionState & /*out*/) const {}
  virtual void
  restoreMapSessionState(const Domain::MapBrushSessionState & /*state*/,
                         const Domain::ChunkedMap * /*map*/) {}

  virtual void renderControls(const HardcodedPaletteContext &ctx,
                              bool horizontal) = 0;
  virtual void renderBody(const HardcodedPaletteContext &ctx,
                          bool horizontal) = 0;
  [[nodiscard]] virtual float
  footerHeight(const HardcodedPaletteContext & /*ctx*/) const noexcept {
    return 0.0f;
  }
  virtual void renderFooter(const HardcodedPaletteContext & /*ctx*/) {}
  virtual void renderModals(const HardcodedPaletteContext & /*ctx*/) {}
  virtual bool jumpToBrush(const HardcodedPaletteContext & /*ctx*/,
                           const Brushes::IBrush * /*brush*/) {
    return false;
  }
};

} // namespace UI
} // namespace MapEditor
