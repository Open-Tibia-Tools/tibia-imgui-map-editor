#pragma once

#include "Brushes/Core/IBrush.h"
#include "Domain/Position.h"
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace MapEditor::Brushes {

/**
 * Single-click brush for setting a town's temple position directly on the map
 * OR picking a coordinate for EditTownDialog without click-through bugs.
 */
class TownTempleBrush : public IBrush {
public:
  static constexpr BrushType kStaticType = BrushType::TownTemple;

  using PickCallback = std::function<void(const Domain::Position &)>;
  using CancelCallback = std::function<void()>;
  using CompletedCallback = std::function<void()>;

  TownTempleBrush() = default;
  ~TownTempleBrush() override = default;

  [[nodiscard]] const std::string &getName() const override { return name_; }
  [[nodiscard]] BrushType getType() const override {
    return kStaticType;
  }
  [[nodiscard]] BrushTraits getTraits() const override {
    return {.actionFamily = BrushActionFamily::PointLike,
            .singleTileHistory = false,
            .supportsGeometricDrag = false,
            .canSmear = false,
            .previewKind = CanvasPreviewKind::TownTemple,
            .mapScoped = true,
            .requiresCanDrawGate = true};
  }
  [[nodiscard]] uint32_t getLookId() const override { return 0; }
  [[nodiscard]] bool isDraggable() const override { return false; }
  [[nodiscard]] bool oneSizeFitsAll() const override { return true; }

  [[nodiscard]] bool canDraw(const Domain::ChunkedMap &map,
                             const Domain::Position &pos) const override;
  bool draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  bool undraw(Domain::ChunkedMap & /*map*/, Domain::Tile * /*tile*/) override {
    return false;
  }

  void setTownId(uint32_t townId, std::string townName = {});
  [[nodiscard]] uint32_t getTownId() const noexcept { return townId_; }

  void beginPickMode(PickCallback onPick, CancelCallback onCancel);
  void setCompletedCallback(CompletedCallback onCompleted) {
    onCompleted_ = std::move(onCompleted);
  }
  [[nodiscard]] bool isPickMode() const noexcept {
    return pickCallback_ != nullptr;
  }

  // Returns true if brush should be restored/cleared after completion.
  bool consumeCompletion(bool &outShouldRestore);
  void cancelPendingPick();

private:
  std::string name_ = "Town Temple";
  uint32_t townId_ = 0;
  PickCallback pickCallback_;
  CancelCallback cancelCallback_;
  CompletedCallback onCompleted_;
  std::optional<Domain::Position> pendingPickedPos_;
  bool appliedDirect_ = false;
};

} // namespace MapEditor::Brushes
