#pragma once

#include "Core/CanvasToolTypes.h"
#include "Domain/Position.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class BrushSettingsService;
class ClientDataService;
namespace Autoborder {
class AutoborderEngine;
}
namespace Map::Fill {
class FillStrategyRegistry;
}
namespace Preview {
class PreviewService;
}
namespace Selection {
class SelectionService;
}
} // namespace MapEditor::Services

namespace MapEditor::Brushes {

class BrushRegistry;
class BrushSelectionState;
class BuiltinBrushSet;
class IBrush;

struct BucketFillResult {
  bool applied = false;
  size_t filledCount = 0;
  bool capped = false;
  std::string capWarning;
  std::string summary;

  [[nodiscard]] explicit operator bool() const noexcept { return applied; }
};

/**
 * Owns Bucket Fill tool mode, spring-loaded Ctrl+D hold state, cached cursor
 * badge formatting, FillStrategyRegistry, and flood-fill / fill-selection
 * execution.
 */
class BrushBucketController {
public:
  using NotifyCallback =
      std::function<void(const std::vector<Domain::Position> &)>;

  struct ExecutionContext {
    Domain::ChunkedMap *map = nullptr;
    Domain::History::HistoryManager *history = nullptr;
    BrushRegistry *registry = nullptr;
    const Services::BrushSettingsService *settings = nullptr;
    const Services::ClientDataService *clientData = nullptr;
    Services::Autoborder::AutoborderEngine *autoborderEngine = nullptr;
    const Services::Preview::PreviewService *previewService = nullptr;
    const NotifyCallback *onTilesMutated = nullptr;
  };

  BrushBucketController();
  ~BrushBucketController();

  BrushBucketController(const BrushBucketController &) = delete;
  BrushBucketController &operator=(const BrushBucketController &) = delete;

  void setSelectionService(
      const Services::Selection::SelectionService *selection) noexcept {
    selectionService_ = selection;
  }

  [[nodiscard]] bool isHoldActive() const noexcept { return bucketHoldActive_; }
  [[nodiscard]] bool isIgnoringCtrlUntilReleased() const noexcept {
    return bucketIgnoreCtrlUntilReleased_;
  }
  [[nodiscard]] uint32_t
  resolveEffectiveModifiers(uint32_t rawModifiers) noexcept;

  void setCursorHint(const std::optional<Core::CanvasCursorSpec> &spec);
  void clearCursorHint() noexcept;
  void resetHoldState() noexcept;
  void syncCursorBadge(const BrushSelectionState &selection);
  void onNonTownTempleBrushSelected(BrushSelectionState &selection);

  [[nodiscard]] std::string_view getBucketCursorBadge() const noexcept;
  [[nodiscard]] bool canFillBrush(const IBrush *brush) const;
  [[nodiscard]] const IBrush *
  getEffectiveBrushForFill(const BrushSelectionState &selection,
                           const BuiltinBrushSet &builtins,
                           const BrushRegistry *registry) const;

  bool enterBucketMode(BrushSelectionState &selection,
                       const BuiltinBrushSet &builtins, bool inStroke,
                       const Domain::ChunkedMap *map,
                       bool ignoreCtrlUntilReleased,
                       const std::function<void()> &cancelWallPushPull);
  bool beginHold(BrushSelectionState &selection,
                 const BuiltinBrushSet &builtins, bool inStroke,
                 const Domain::ChunkedMap *map,
                 const std::function<void()> &cancelWallPushPull);
  void endHold(BrushSelectionState &selection);
  void cancelBucketMode(BrushSelectionState &selection);

  [[nodiscard]] BucketFillResult confirmBucketAt(
      const ExecutionContext &exec, const BrushSelectionState &selection,
      const Domain::Position &pos, uint32_t modifiers = 0,
      std::span<const Domain::Position> explicitMask = {},
      uint16_t hoveredItemId = 0);

  [[nodiscard]] BucketFillResult applyFillToSelection(
      const ExecutionContext &exec, const BrushSelectionState &selection,
      const BuiltinBrushSet &builtins,
      std::span<const Domain::Position> selectionPositions);

  [[nodiscard]] std::optional<Core::CanvasCursorSpec>
  getActiveCursorSpec(const BrushSelectionState &selection) const noexcept;

private:
  struct BucketCursorHint {
    Core::CanvasCursorKind kind = Core::CanvasCursorKind::Bucket;
    const char *iconGlyph = nullptr;
    uint32_t badgeAccentArgb = 0xFFFFC864u;
    std::string badgeText;
  };

  bool bucketHoldActive_ = false;
  bool bucketIgnoreCtrlUntilReleased_ = false;
  std::unique_ptr<Services::Map::Fill::FillStrategyRegistry> fillRegistry_;
  const Services::Selection::SelectionService *selectionService_ = nullptr;
  std::optional<BucketCursorHint> cursorHint_;
  std::string cachedBadgeText_;
  Core::CanvasCursorKind cachedBadgeKind_ = Core::CanvasCursorKind::Bucket;
  uint32_t cachedBadgeAccent_ = 0xFFFFC864u;
};

} // namespace MapEditor::Brushes
