#pragma once

#include "IZonePanelView.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Widgets/EntityListToolbar.h"
#include <cstdint>
#include <string>
#include <unordered_set>

namespace MapEditor::UI {

/**
 * Canary named-zone panel matching RME Redux palette_zones:
 * sort/expand/collapse/search toolbar, collapsible 44px Zone -> Area cards
 * with Golden-Ratio HSV "zone" badges, fixed footer [+ Add][Rename][- Remove],
 * Pattern A modals + delete confirmation, ZoneBrush & overlay integration.
 */
class CanaryZonePanelView final : public IZonePanelView {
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

  void selectZone(const ZonePanelContext &ctx, uint16_t &activeZoneId,
                  uint16_t zoneId, const std::string &name, bool activateBrush);
  void requestDeleteZone(const ZonePanelContext &ctx, uint16_t zoneId);
  void renderNameModal(const ZonePanelContext &ctx, uint16_t &activeZoneId);

  char filterBuffer_[128] = {};
  EntitySortMode sortMode_ = EntitySortMode::DefaultAsc;
  std::unordered_set<uint16_t> expandedZones_;
  uint16_t selectedZoneId_ = 0;
  int selectedClusterIndex_ = -1;
  bool expandAllPending_ = false;
  bool collapseAllPending_ = false;

  bool shouldOpenNameModal_ = false;
  bool nameModalOpen_ = false;
  bool nameModalIsRename_ = false;
  uint16_t renameZoneId_ = 0;
  char nameBuf_[128] = {};

  uint16_t pendingDeleteZoneId_ = 0;
  std::string pendingCloseNameModalTitle_;
  ConfirmationDialog deleteConfirm_;
};

} // namespace MapEditor::UI
