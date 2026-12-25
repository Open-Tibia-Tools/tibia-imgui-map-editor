#pragma once

#include "Brushes/BrushDragShapes.h"
#include "Domain/Position.h"
#include "Services/Map/WallPushPull.h"
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class BrushSettingsService;
namespace Preview {
class PreviewService;
}
} // namespace MapEditor::Services

namespace MapEditor::Brushes {

class BrushRegistry;
class IBrush;

/**
 * Owns Alt-drag Wall Push/Pull rubber-band stroke state, preview updates,
 * and cursor badge formatting.
 */
class WallPushPullStroke {
public:
  struct Context {
    Domain::ChunkedMap *map = nullptr;
    Domain::History::HistoryManager *history = nullptr;
    BrushRegistry *registry = nullptr;
    const Services::BrushSettingsService *settings = nullptr;
    Services::Preview::PreviewService *previewService = nullptr;
    std::function<void()> onRestorePreview;
  };

  struct FinishResult {
    bool applied = false;
    bool fallbackToAltClick = false;
    Domain::Position origin{0, 0, 0};
    std::vector<Domain::Position> changedPositions;
  };

  [[nodiscard]] bool isActive() const noexcept { return armed_; }

  bool beginCandidate(const IBrush *activeBrush, uint32_t modifiers,
                      bool eraseMode, bool geometricDragActive,
                      const Domain::ChunkedMap *map,
                      const BrushRegistry *registry) noexcept;
  bool continueAt(const Context &ctx, const Domain::Position &pos);
  FinishResult finish(const Context &ctx);
  void refreshPreview(const Context &ctx);
  void cancel(const std::function<void()> &onRestorePreview);

  [[nodiscard]] std::optional<BrushCursorBadge> getCursorBadge() const noexcept;

private:
  void clearState() noexcept;
  void updateCachedBadge();

  bool armed_ = false;
  bool hasOrigin_ = false;
  bool moved_ = false;
  bool abortedEmpty_ = false;
  bool previewInstalled_ = false;
  uint32_t seed_ = 0u;
  Domain::Position origin_{0, 0, 0};
  Domain::Position cursor_{0, 0, 0};
  Services::Map::WallPushPullPlan plan_;
  std::string cachedBadgeText_;
  uint32_t cachedBadgeAccent_ = 0xFFCCCCCCu;
};

} // namespace MapEditor::Brushes
