#pragma once

#include "Core/ScopedOwnerToken.h"
#include "UI/Dialogs/EditTownDialog.h"
#include "UI/Widgets/EntityListToolbar.h"
#include "UI/Windows/Palettes/IHardcodedPalette.h"

#include <array>
#include <cstdint>

namespace MapEditor::UI {

/**
 * Hardcoded "Town" palette replacing legacy EditTownsDialog, matching RME Redux
 * layout with 2x2 footer ([+ Add][Edit] / [- Remove][Set Temple]), single-town
 * EditTownDialog, TownTempleBrush integration, and IFeedbackSink confirmation.
 */
class TownPaletteView final : public IHardcodedPalette {
public:
  [[nodiscard]] std::string_view id() const noexcept override { return "town"; }
  [[nodiscard]] std::string_view displayName() const noexcept override {
    return "Town";
  }
  [[nodiscard]] const char *icon() const noexcept override;
  [[nodiscard]] const char *shortcutHint() const noexcept override {
    return "T";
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

  [[nodiscard]] EditTownDialog &getEditDialog() noexcept { return editDialog_; }
  [[nodiscard]] const EditTownDialog &getEditDialog() const noexcept {
    return editDialog_;
  }

private:
  void requestDeleteTown(const HardcodedPaletteContext &ctx, uint32_t townId);
  void executeDeleteTown(const HardcodedPaletteContext &ctx, uint32_t delId);
  void activateSetTemple(const HardcodedPaletteContext &ctx, uint32_t townId);

  std::array<char, 128> filterBuffer_{};
  EntitySortMode sortMode_ = EntitySortMode::DefaultAsc;
  uint32_t selectedTownId_ = 0;
  Brushes::BrushController *lastBrushController_ = nullptr;
  Core::ICanvasModeService *lastModeCoordinator_ = nullptr;

  EditTownDialog editDialog_;
  Core::ScopedOwner feedbackOwner_;
};

} // namespace MapEditor::UI
