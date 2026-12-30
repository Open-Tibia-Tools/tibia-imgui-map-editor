#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace MapEditor {
namespace Domain {
class ChunkedMap;
struct Position;
namespace History {
class HistoryManager;
}
} // namespace Domain

namespace Core {
class ICanvasModeService;
namespace UserFeedback {
class IFeedbackSink;
}
} // namespace Core

namespace Brushes {
class BrushController;
}

namespace UI {

struct ZonePanelContext {
  Domain::ChunkedMap *map = nullptr;
  Domain::History::HistoryManager *history = nullptr;
  Brushes::BrushController *brushController = nullptr;
  Core::ICanvasModeService *modeCoordinator = nullptr;
  Core::UserFeedback::IFeedbackSink *feedbackSink = nullptr;
  std::function<void(const Domain::Position &)> onNavigateToPosition;
  std::function<void()> onMapModified;
  std::function<void(uint16_t)> onActiveZoneChanged;
};

class IZonePanelView {
public:
  virtual ~IZonePanelView() = default;

  [[nodiscard]] virtual std::string_view systemId() const noexcept = 0;
  [[nodiscard]] virtual std::string_view displayName() const noexcept = 0;
  [[nodiscard]] virtual std::unique_ptr<IZonePanelView> clone() const = 0;
  virtual void onSessionUnbound() {}

  virtual void renderControls(const ZonePanelContext &ctx,
                              uint16_t &activeZoneId) = 0;
  virtual void renderBody(const ZonePanelContext &ctx,
                          uint16_t &activeZoneId) = 0;
  [[nodiscard]] virtual float footerHeight() const noexcept { return 0.0f; }
  virtual void renderFooter(const ZonePanelContext & /*ctx*/,
                            uint16_t & /*activeZoneId*/) {}
  virtual void renderModals(const ZonePanelContext & /*ctx*/,
                            uint16_t & /*activeZoneId*/) {}
};

} // namespace UI
} // namespace MapEditor
