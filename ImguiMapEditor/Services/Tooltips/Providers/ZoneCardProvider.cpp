#include "Services/Tooltips/Providers/ZoneCardProvider.h"

#include "Domain/ChunkedMap.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "Domain/Zones/TileZoneStoreBase.h"
#include "Services/Tooltips/Providers/CardFormatUtils.h"
#include "Services/ViewSettings.h"
#include <format>
#include <span>
#include <string>

namespace MapEditor::Services::Tooltips {
namespace {

void emitZoneClusters(const MapCardCollectContext &ctx, uint16_t zone_id,
                      std::string_view zone_name, size_t total_sqm,
                      std::span<const Domain::CachedZoneCluster> clusters) {
  using namespace Core::Tooltips;
  if (clusters.empty()) {
    return;
  }
  const Domain::ZoneColor rgb = Domain::TileZoneStoreBase::colorForId(zone_id);
  const size_t area_count = clusters.size();
  const std::string title =
      zone_name.empty() ? std::format("Zone {}", zone_id)
                        : sanitizeAsciiLabel(zone_name, "Zone");
  const std::string pill = std::format("#{}", zone_id);

  for (const auto &cluster : clusters) {
    if (!ctx.region.contains(cluster.anchor)) {
      continue;
    }

    TooltipCardData card;
    card.title = title;
    card.subtitle.clear();
    card.headerRightPill = pill;
    card.accent = TooltipCardAccent::Zone;
    card.headerAccentOverride = TooltipColorSwatch{rgb.r, rgb.g, rgb.b};
    card.headerCustomBadge = TooltipCustomBadge{
        .r = rgb.r,
        .g = rgb.g,
        .b = rgb.b,
        .fullLabel = "zone",
        .shortLabel = "z",
    };
    if (ctx.zoom_tier != MapCardZoomTier::Macro) {
      card.leftFields.push_back(TooltipField{
          .label = "Area",
          .value = std::format("{} sqm", cluster.tile_count),
          .tone = TooltipFieldTone::Default,
      });
      card.leftFields.push_back(TooltipField{
          .label = "Total",
          .value = std::format("{} sqm ({} area{})", total_sqm, area_count,
                               area_count == 1u ? "" : "s"),
          .tone = TooltipFieldTone::Default,
      });
    }

    MapCardInteraction interaction{.copy_name = card.title};
    ctx.out_cards.push_back(MapCardEntry{
        .anchor = cluster.anchor,
        .provider_id = ZoneCardProvider::kProviderId,
        .min_tier = MapCardZoomTier::Macro,
        .sort_priority = ZoneCardProvider::kSortPriority,
        .highlight_entity_id = zone_id,
        .filter_slot = BuiltinMapCardSlots::kZones,
        .card = std::move(card),
        .interaction = std::move(interaction),
    });
  }
}

} // namespace

bool ZoneCardProvider::isEnabled(
    const Domain::ChunkedMap &map, const ViewSettings &settings,
    const MapCardRuntimeFlags &flags) const noexcept {
  const auto *store = map.getZoneStore();
  return settings.show_tooltips &&
         settings.map_card_filters.isSlotEnabled(
             Core::Tooltips::BuiltinMapCardSlots::kZones) &&
         !flags.show_as_minimap && map.getFormatProfile().hasZones() && store &&
         !store->empty();
}

void ZoneCardProvider::collect(const MapCardCollectContext &ctx) const {
  if (const auto *canary = ctx.map.getCanaryZoneStore()) {
    for (const uint16_t zid : canary->getUsedZoneIds()) {
      emitZoneClusters(ctx, zid, canary->getZoneName(zid),
                       canary->getTileCount(zid),
                       canary->getClustersForZone(zid));
    }
    return;
  }
  if (const auto *tfs = ctx.map.getTfsZoneStore()) {
    for (const uint16_t zid : tfs->getUsedZoneIds()) {
      emitZoneClusters(ctx, zid, {}, tfs->getTileCount(zid),
                       tfs->getClustersForZone(zid));
    }
  }
}

} // namespace MapEditor::Services::Tooltips
