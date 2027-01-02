#include "Services/Tooltips/Providers/HouseCardProvider.h"

#include "Core/TileIndicatorTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/HouseMetrics.h"
#include "Services/Tooltips/Providers/CardFormatUtils.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <format>
#include <optional>
#include <unordered_map>
#include <vector>

namespace MapEditor::Services::Tooltips {

bool HouseCardProvider::isEnabled(
    const Domain::ChunkedMap &map, const ViewSettings &settings,
    const MapCardRuntimeFlags &flags) const noexcept {
  return settings.show_tooltips &&
         settings.map_card_filters.isSlotEnabled(
             Core::Tooltips::BuiltinMapCardSlots::kHouses) &&
         !flags.show_as_minimap && !map.getHouses().empty();
}

void HouseCardProvider::collect(const MapCardCollectContext &ctx) const {
  using namespace Core::Tooltips;
  const auto &houses = ctx.map.getHouses();
  if (houses.empty()) {
    return;
  }

  std::vector<const Domain::House *> sorted;
  sorted.reserve(houses.size());
  for (const auto &[id, house_ptr] : houses) {
    (void)id;
    if (!house_ptr) {
      continue;
    }
    sorted.push_back(house_ptr.get());
  }
  std::sort(sorted.begin(), sorted.end(),
            [](const Domain::House *a, const Domain::House *b) {
              return a->id < b->id;
            });

  std::optional<std::unordered_map<uint32_t, size_t>> fallback_sqm;

  const auto guild_visual =
      Core::getTileIndicatorVisual(Core::TileIndicatorType::GuildHall);

  for (const Domain::House *house : sorted) {
    const Domain::HouseFloorSummary summary =
        Domain::computeHouseFloorSummary(ctx.map, *house, ctx.region.floor);
    if (summary.tile_count == 0u || summary.max_x < ctx.region.min_x ||
        summary.min_x > ctx.region.max_x || summary.max_y < ctx.region.min_y ||
        summary.min_y > ctx.region.max_y ||
        !ctx.region.contains(summary.anchor)) {
      continue;
    }

    TooltipCardData card;
    card.title = sanitizeAsciiLabel(
        house->name, house->is_guildhall ? "Guildhall" : "House");
    card.subtitle.clear();
    card.headerRightPill = std::format("#{}", house->id);
    card.accent = TooltipCardAccent::House;
    card.headerBadge = house->is_guildhall ? TooltipHeaderBadge::GuildHall
                                           : TooltipHeaderBadge::House;
    if (house->is_guildhall) {
      card.headerAccentOverride =
          TooltipColorSwatch{guild_visual.r, guild_visual.g, guild_visual.b};
    }

    if (ctx.zoom_tier != MapCardZoomTier::Macro) {
      if (house->tiles.empty() && !fallback_sqm.has_value()) {
        fallback_sqm = Domain::computeFallbackHouseWalkableSizes(ctx.map);
      }
      const size_t sqm = Domain::computeHouseWalkableSize(
          ctx.map, *house, fallback_sqm ? &(*fallback_sqm) : nullptr);
      card.leftFields.push_back(TooltipField{
          .label = "Rent",
          .value = std::format("{} gp", formatUintWithCommas(house->rent)),
          .tone = TooltipFieldTone::Default,
      });
      card.leftFields.push_back(TooltipField{
          .label = "Size",
          .value = std::format("{} sqm", sqm),
          .tone = TooltipFieldTone::Default,
      });
      if (house->town_id > 0u) {
        if (const auto *town = ctx.map.getTown(house->town_id)) {
          const std::string town_name = sanitizeAsciiLabel(town->name, "");
          if (!town_name.empty()) {
            card.leftFields.push_back(TooltipField{
                .label = "Town",
                .value = town_name,
                .tone = TooltipFieldTone::Default,
            });
          }
        }
      }
    }

    MapCardInteraction interaction{.copy_name = card.title};
    ctx.out_cards.push_back(MapCardEntry{
        .anchor = summary.anchor,
        .provider_id = kProviderId,
        .min_tier = minZoomTier(),
        .sort_priority = kSortPriority,
        .highlight_entity_id = house->id,
        .filter_slot = BuiltinMapCardSlots::kHouses,
        .card = std::move(card),
        .interaction = std::move(interaction),
    });
  }
}

} // namespace MapEditor::Services::Tooltips
