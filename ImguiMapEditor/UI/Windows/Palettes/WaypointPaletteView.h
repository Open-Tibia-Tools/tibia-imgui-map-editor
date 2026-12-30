#pragma once

#include "Core/ScopedOwnerToken.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/EntityListToolbar.h"
#include "UI/Windows/Palettes/IHardcodedPalette.h"

#include <array>
#include <string>

namespace MapEditor::UI {

/**
 * Hardcoded "Waypoint" palette matching RME Redux layout, unplaced waypoint
 * support, Add/Rename Pattern A modals, IFeedbackSink delete confirmation,
 * PPM with Copy Position, WaypointBrush activation, and full HistoryManager
 * undo/redo.
 */
class WaypointPaletteView final : public IHardcodedPalette {
public:
  [[nodiscard]] std::string_view id() const noexcept override {
    return "waypoint";
  }
  [[nodiscard]] std::string_view displayName() const noexcept override {
    return "Waypoint";
  }
  [[nodiscard]] const char *icon() const noexcept override;
  [[nodiscard]] const char *shortcutHint() const noexcept override {
    return "W";
  }

  void onActivated(const HardcodedPaletteContext &ctx) override;
  void onSessionUnbound() override;
  void onMapSessionChanged() override;
  void saveMapSessionState(Domain::MapBrushSessionState &out) const override;
  void restoreMapSessionState(const Domain::MapBrushSessionState &state,
                              const Domain::ChunkedMap *map) override;
  void renderControls(const HardcodedPaletteContext &ctx,
                      bool horizontal) override;
  void renderBody(const HardcodedPaletteContext &ctx,
                  bool horizontal) override;
  [[nodiscard]] float
  footerHeight(const HardcodedPaletteContext &ctx) const noexcept override;
  void renderFooter(const HardcodedPaletteContext &ctx) override;
  void renderModals(const HardcodedPaletteContext &ctx) override;

  void openAddWaypointModal() noexcept;

private:
  void selectWaypoint(const HardcodedPaletteContext &ctx,
                      const std::string &name, bool activateBrush);
  void requestDeleteWaypoint(const HardcodedPaletteContext &ctx,
                             const std::string &name);
  void executeDeleteWaypoint(const HardcodedPaletteContext &ctx,
                             const std::string &delName);
  void renderNameModal(const HardcodedPaletteContext &ctx);

  std::array<char, 128> filterBuffer_{};
  EntitySortMode sortMode_ = EntitySortMode::DefaultAsc;
  std::string selectedName_;
  Brushes::BrushController *lastBrushController_ = nullptr;
  Core::ICanvasModeService *lastModeCoordinator_ = nullptr;

  bool shouldOpenNameModal_ = false;
  bool nameModalOpen_ = false;
  bool nameModalIsRename_ = false;
  std::string renameSourceName_;
  std::array<char, 128> nameBuf_{};
  Utils::DialogEscapeGuard name_modal_escape_guard_{};

  Core::ScopedOwner feedbackOwner_;
};

} // namespace MapEditor::UI
