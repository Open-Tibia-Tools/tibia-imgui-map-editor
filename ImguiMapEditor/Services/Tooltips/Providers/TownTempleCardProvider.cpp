#include "Services/Tooltips/Providers/TownTempleCardProvider.h"

#include "Domain/ChunkedMap.h"
#include "Services/Tooltips/Providers/CardFormatUtils.h"
#include "Services/ViewSettings.h"
#include <format>

namespace MapEditor::Services::Tooltips {

bool TownTempleCardProvider::isEnabled(
    const Domain::ChunkedMap &map, const ViewSettings &settings,
    const MapCardRuntimeFlags &flags) const noexcept {
  return settings.show_tooltips &&
         settings.map_card_filters.isSlotEnabled(
             Core::Tooltips::BuiltinMapCardSlots::kTowns) &&
         !flags.show_as_minimap && !map.getTowns().empty();
}

void TownTempleCardProvider::collect(const MapCardCollectContext &ctx) const {
  using namespace Core::Tooltips;
  for (const auto &town : ctx.map.getTowns()) {
    const Domain::Position &pos = town.temple_position;
    if (!pos.isPositive() || !ctx.region.contains(pos)) {
      continue;
    }

    TooltipCardData card;
    card.title = sanitizeAsciiLabel(town.name, "Town");
    card.subtitle.clear();
    card.headerRightPill = std::format("#{}", town.id);
    card.accent = TooltipCardAccent::TownTemple;
    card.headerBadge = TooltipHeaderBadge::TownTemple;
    if (ctx.zoom_tier != MapCardZoomTier::Macro) {
      card.leftFields.push_back(TooltipField{
          .label = "Temple",
          .value = std::format("{}, {}, {}", pos.x, pos.y, pos.z),
          .tone = TooltipFieldTone::Default,
      });
    }

    MapCardInteraction interaction{.copy_name = card.title};
    ctx.out_cards.push_back(MapCardEntry{
        .anchor = pos,
        .provider_id = kProviderId,
        .min_tier = minZoomTier(),
        .sort_priority = kSortPriority,
        .highlight_entity_id = town.id,
        .filter_slot = BuiltinMapCardSlots::kTowns,
        .card = std::move(card),
        .interaction = std::move(interaction),
    });
  }
}

} // namespace MapEditor::Services::Tooltips
