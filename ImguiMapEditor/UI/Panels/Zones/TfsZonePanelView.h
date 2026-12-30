#pragma once

#include "Core/ScopedOwnerToken.h"
#include "IZonePanelView.h"
#include "UI/Widgets/EntityListToolbar.h"
#include <array>
#include <cstdint>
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

  void requestClearZone(const ZonePanelContext &ctx, uint16_t zoneId);

private:
  void selectZoneId(const ZonePanelContext &ctx, uint16_t &activeZoneId,
                    uint16_t zoneId, bool activateBrush);
  void executeClearZone(const ZonePanelContext &ctx, uint16_t delId);
  void renderZoneRow(const ZonePanelContext &ctx, uint16_t &activeZoneId,
                     uint16_t zid, bool headerMatched,
                     const std::vector<Domain::CachedZoneCluster> &clusters,
                     size_t tileCount, std::string_view needle, ImDrawList *dl,
                     float availW, float cardH,
                     const PaletteSlotColors &colors);
  void renderClusterRow(const ZonePanelContext &ctx, uint16_t &activeZoneId,
                        uint16_t zid, const Domain::CachedZoneCluster &cl,
                        size_t k, const Domain::ZoneColor &color,
                        ImDrawList *dl, float availW, float cardH,
                        const PaletteSlotColors &colors);

  std::array<char, 64> filterBuffer_{};
  EntitySortMode sortMode_ = EntitySortMode::DefaultAsc;
  std::unordered_set<uint16_t> expandedZones_;
  int selectedClusterIndex_ = -1;
  bool expandAllPending_ = false;
  bool collapseAllPending_ = false;
  Core::ScopedOwner feedbackOwner_;
};

} // namespace MapEditor::UI
