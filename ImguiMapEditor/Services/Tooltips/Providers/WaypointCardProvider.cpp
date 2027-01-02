#include "Services/Tooltips/Providers/WaypointCardProvider.h"

#include "Domain/ChunkedMap.h"
#include "Services/Tooltips/Providers/CardFormatUtils.h"
#include "Services/ViewSettings.h"
#include <format>

namespace MapEditor::Services::Tooltips {

bool WaypointCardProvider::isEnabled(
    const Domain::ChunkedMap &map, const ViewSettings &settings,
    const MapCardRuntimeFlags &flags) const noexcept {
  return settings.show_tooltips &&
         settings.map_card_filters.isSlotEnabled(
             Core::Tooltips::BuiltinMapCardSlots::kWaypoints) &&
         !flags.show_as_minimap && !map.getWaypoints().empty();
}

void WaypointCardProvider::collect(const MapCardCollectContext &ctx) const {
  using namespace Core::Tooltips;
  for (const auto &wp : ctx.map.getWaypoints()) {
    const Domain::Position &pos = wp.position;
    if (!pos.isPositive() || !ctx.region.contains(pos)) {
      continue;
    }

    TooltipCardData card;
    card.title = sanitizeAsciiLabel(wp.name, "Waypoint");
    card.subtitle.clear();
    card.accent = TooltipCardAccent::Waypoint;
    card.headerBadge = TooltipHeaderBadge::Waypoint;
    if (ctx.zoom_tier != MapCardZoomTier::Macro) {
      card.leftFields.push_back(TooltipField{
          .label = "Position",
          .value = std::format("{}, {}, {}", pos.x, pos.y, pos.z),
          .tone = TooltipFieldTone::Waypoint,
      });
    }

    MapCardInteraction interaction{.copy_name = card.title};
    ctx.out_cards.push_back(MapCardEntry{
        .anchor = pos,
        .provider_id = kProviderId,
        .min_tier = minZoomTier(),
        .sort_priority = kSortPriority,
        .filter_slot = BuiltinMapCardSlots::kWaypoints,
        .card = std::move(card),
        .interaction = std::move(interaction),
    });
  }
}

} // namespace MapEditor::Services::Tooltips
