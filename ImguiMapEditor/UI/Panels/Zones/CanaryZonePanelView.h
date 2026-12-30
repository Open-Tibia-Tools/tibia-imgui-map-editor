#pragma once

#include "Core/ScopedOwnerToken.h"
#include "IZonePanelView.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/EntityListToolbar.h"
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

struct ImDrawList;

namespace MapEditor::Domain {
struct CachedZoneCluster;
struct ZoneColor;
} // namespace MapEditor::Domain

namespace MapEditor::UI {

struct PaletteSlotColors;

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

  void openAddZoneModal() noexcept;
  void requestDeleteZone(const ZonePanelContext &ctx, uint16_t zoneId);

private:
  void selectZone(const ZonePanelContext &ctx, uint16_t &activeZoneId,
                  uint16_t zoneId, const std::string &name, bool activateBrush);
  void executeDeleteZone(const ZonePanelContext &ctx, uint16_t delId);
  void renderNameModal(const ZonePanelContext &ctx, uint16_t &activeZoneId);
  void renderZoneRow(const ZonePanelContext &ctx, uint16_t &activeZoneId,
                     uint16_t zid, const std::string &name, bool headerMatched,
                     const std::vector<Domain::CachedZoneCluster> &clusters,
                     size_t tileCount, std::string_view needle,
                     ImDrawList *dl, float availW, float cardH,
                     const PaletteSlotColors &colors);
  void renderClusterRow(const ZonePanelContext &ctx, uint16_t &activeZoneId,
                        uint16_t zid, const std::string &name,
                        const Domain::CachedZoneCluster &cl, size_t k,
                        const Domain::ZoneColor &color, ImDrawList *dl,
                        float availW, float cardH,
                        const PaletteSlotColors &colors);

  std::array<char, 128> filterBuffer_{};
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
  std::array<char, 128> nameBuf_{};

  uint16_t deletedActiveZoneId_ = 0;
  Utils::DialogEscapeGuard name_modal_escape_guard_{};
  Core::ScopedOwner feedbackOwner_;
};

} // namespace MapEditor::UI
