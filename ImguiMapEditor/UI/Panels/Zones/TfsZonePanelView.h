#pragma once

#include "IZonePanelView.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Widgets/EntityListToolbar.h"
#include <cstdint>
#include <unordered_set>

namespace MapEditor::UI {

/**
 * TFS numeric-zone panel sharing RME Redux toolbar, Golden-Ratio HSV "zone"
 * badges, collapsible Zone -> Area cluster tree, ZoneBrush integration, and
 * Clear Zone confirmation with full HistoryManager undo/redo.
 */
class TfsZonePanelView final : public IZonePanelView {
public:
  [[nodiscard]] std::string_view systemId() const noexcept override;
  [[nodiscard]] std::string_view displayName() const noexcept override;
  [[nodiscard]] std::unique_ptr<IZonePanelView> clone() const override;
  void onSessionUnbound() override;

  void renderControls(const ZonePanelContext &ctx,
                      uint16_t &activeZoneId) override;
  void renderBody(const ZonePanelContext &ctx,
                  uint16_t &activeZoneId) override;
  [[nodiscard]] float footerHeight() const noexcept override;
  void renderFooter(const ZonePanelContext &ctx,
                    uint16_t &activeZoneId) override;
  void renderModals(const ZonePanelContext &ctx,
                    uint16_t &activeZoneId) override;

private:
  friend struct PaletteModalDrainTestAccess;

  void selectZoneId(const ZonePanelContext &ctx, uint16_t &activeZoneId,
                    uint16_t zoneId, bool activateBrush);
  void requestClearZone(const ZonePanelContext &ctx, uint16_t zoneId);

  char filterBuffer_[64] = {};
  EntitySortMode sortMode_ = EntitySortMode::DefaultAsc;
  std::unordered_set<uint16_t> expandedZones_;
  int selectedClusterIndex_ = -1;
  bool expandAllPending_ = false;
  bool collapseAllPending_ = false;
  uint16_t pendingClearZoneId_ = 0;
  ConfirmationDialog clearConfirm_;
};

} // namespace MapEditor::UI
