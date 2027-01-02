#include "Services/Tooltips/Providers/TileAttributeCardProvider.h"

#include "Core/Tooltips/TooltipTextWrap.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Tooltips/Providers/CardFormatUtils.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <string_view>

namespace MapEditor::Services::Tooltips {
namespace {

[[nodiscard]] const Domain::ItemType *
resolveItemType(const Domain::Item &item,
                const ClientDataService *client_data) noexcept {
  if (const auto *type = item.getType()) {
    return type;
  }
  return client_data ? client_data->getItemTypeByServerId(item.getServerId())
                     : nullptr;
}

[[nodiscard]] bool
hasQualifyingAttributes(const Domain::Item &item,
                        bool is_ground, bool is_depot,
                        Core::Tooltips::MapCardZoomTier zoom_tier) noexcept {
  const auto *dest = item.getTeleportDestination();
  if (is_depot || item.getActionId() > 0u || item.getUniqueId() > 0u ||
      !item.getText().empty() ||
      (dest != nullptr && dest->isValid())) {
    return true;
  }
  if (is_ground) {
    return false;
  }
  // Plain containers without other attributes only show at ContainerGrid tier;
  // empty containers with no other attributes are suppressed (Redux parity).
  return zoom_tier == Core::Tooltips::MapCardZoomTier::ContainerGrid &&
         item.isContainer();
}

[[nodiscard]] Core::Tooltips::TooltipCardAccent
resolveItemAccent(const Domain::Item &item,
                  const Domain::ItemType *type) noexcept {
  using Acc = Core::Tooltips::TooltipCardAccent;
  const auto *dest = item.getTeleportDestination();
  if ((dest != nullptr && dest->isValid()) || (type && type->isTeleport())) {
    return Acc::Teleport;
  }
  if (item.getDoorId() > 0u || (type && type->isDoor())) {
    return Acc::Door;
  }
  if (item.getDepotId() > 0u || (type && type->isDepot())) {
    return Acc::Depot;
  }
  if (!item.getText().empty()) {
    return Acc::Text;
  }
  return Acc::Item;
}

void appendContainerGrid(const Domain::Item &item, const Domain::ItemType *type,
                         Core::Tooltips::TooltipCardData &card) {
  using namespace Core::Tooltips;
  const auto &contents = item.getContainerItems();
  const size_t type_cap = type ? static_cast<size_t>(type->containerSize()) : 0u;
  const size_t capacity = std::max(type_cap, contents.size());
  if (contents.empty() && capacity == 0u) {
    return;
  }

  TooltipSpatialGrid grid;
  grid.title = (capacity > 0u)
                   ? std::format("Contents ({}/{})", contents.size(), capacity)
                   : std::format("Contents ({})", contents.size());
  grid.cols = TileAttributeCardProvider::kContainerGridCols;

  const size_t shown = std::min(
      contents.size(), TileAttributeCardProvider::kMaxVisibleContainerSlots);
  grid.slots.reserve(shown + (capacity > shown ? 1u : 0u));

  for (size_t i = 0u; i < shown; ++i) {
    const auto &child = contents[i];
    if (!child) {
      continue;
    }
    grid.slots.push_back(TooltipTileSlot{
        .itemId = child->getServerId(),
        .subtype = child->getSubtype(),
        .stackCount = child->getCount(),
    });
  }

  if (capacity > shown) {
    const size_t remaining = std::min<size_t>(
        capacity - shown, std::numeric_limits<uint16_t>::max());
    grid.slots.push_back(TooltipTileSlot{
        .overflowCount = static_cast<uint16_t>(remaining),
        .overflowStyle = TooltipOverflowStyle::PrefixPlus,
    });
  }

  if (!grid.slots.empty()) {
    grid.rows =
        (static_cast<int>(grid.slots.size()) + grid.cols - 1) / grid.cols;
    card.spatialGrids.push_back(std::move(grid));
  }
}

void emitItemCard(const Domain::Tile &tile, const Domain::Item &item,
                  bool is_ground, const MapCardCollectContext &ctx) {
  using namespace Core::Tooltips;
  const uint32_t sid = item.getServerId();
  if (sid == 0u) {
    return;
  }
  const Domain::ItemType *type = resolveItemType(item, ctx.client_data);
  const bool is_depot =
      (type != nullptr && type->isDepot()) || item.getDepotId() > 0u;
  if (!hasQualifyingAttributes(item, is_ground, is_depot, ctx.zoom_tier)) {
    return;
  }

  const Domain::Position *dest = item.getTeleportDestination();
  const bool has_valid_teleport = (dest != nullptr && dest->isValid());

  TooltipCardData card;
  const std::string fallback_name = is_ground ? "Ground" : "Item";
  card.title = (type && !type->name.empty())
                   ? sanitizeAsciiLabel(type->name, fallback_name)
                   : fallback_name;

  const bool is_pure_stackable =
      type && type->isStackable() && !type->isFluidContainer() &&
      !type->isSplash();
  const bool show_count =
      !is_ground && item.getCount() > 1u &&
      (is_pure_stackable || (!type && !item.hasSpecialAttributes()));
  card.subtitle.clear();
  card.headerRightPill = show_count
                             ? std::format("#{} x{}", sid, item.getCount())
                             : std::format("#{}", sid);
  card.accent = resolveItemAccent(item, type);
  card.headerItemId = sid;
  card.headerSubtype = item.getSubtype();
  card.twoColumn = false;

  if (item.getActionId() > 0u) {
    card.leftFields.push_back(TooltipField{
        .label = "Action ID",
        .value = std::to_string(item.getActionId()),
        .tone = TooltipFieldTone::ActionId,
    });
  }
  if (item.getUniqueId() > 0u) {
    card.leftFields.push_back(TooltipField{
        .label = "Unique ID",
        .value = std::to_string(item.getUniqueId()),
        .tone = TooltipFieldTone::UniqueId,
    });
  }
  if (item.getDoorId() > 0u) {
    card.leftFields.push_back(TooltipField{
        .label = "Door ID",
        .value = std::to_string(item.getDoorId()),
        .tone = TooltipFieldTone::DoorId,
    });
  }
  if (is_depot) {
    const uint32_t depot_id = item.getDepotId();
    std::string town_val;
    if (depot_id > 0u) {
      if (const auto *town = ctx.map.getTown(depot_id)) {
        const std::string town_name = sanitizeAsciiLabel(town->name, "");
        town_val = town_name.empty()
                       ? std::format("Undefined (#{})", depot_id)
                       : std::format("{} (#{})", town_name, depot_id);
      } else {
        town_val = std::format("Undefined (#{})", depot_id);
      }
    } else {
      town_val = "No Town";
    }
    card.leftFields.push_back(TooltipField{
        .label = "Town",
        .value = std::move(town_val),
        .tone = TooltipFieldTone::DepotId,
    });
  }
  if (has_valid_teleport) {
    card.leftFields.push_back(TooltipField{
        .label = "Destination",
        .value = std::format("{}, {}, {}", dest->x, dest->y, dest->z),
        .tone = TooltipFieldTone::Teleport,
    });
  }
  if (!is_ground && type && type->hasCharges() && item.getCharges() > 0u) {
    card.leftFields.push_back(TooltipField{
        .label = "Charges",
        .value = std::to_string(item.getCharges()),
        .tone = TooltipFieldTone::Default,
    });
  }

  const std::string norm_text = normalizeReadableText(item.getText());
  if (!norm_text.empty()) {
    card.readableText = norm_text;
    card.maxReadableTextLines = TileAttributeCardProvider::kMaxReadableTextLines;
  }

  const bool is_container_item =
      !is_ground && !is_depot &&
      (item.isContainer() || (type && type->isContainer()));
  if (is_container_item && ctx.zoom_tier == MapCardZoomTier::ContainerGrid) {
    appendContainerGrid(item, type, card);
  }

  if (card.leftFields.empty() && card.readableText.empty() &&
      card.spatialGrids.empty()) {
    return;
  }

  uint8_t filter_slot = BuiltinMapCardSlots::kItems;
  if (has_valid_teleport || (type != nullptr && type->isTeleport())) {
    filter_slot = BuiltinMapCardSlots::kTeleports;
  } else if (is_depot) {
    filter_slot = BuiltinMapCardSlots::kDepots;
  } else if (item.getDoorId() > 0u || (type != nullptr && type->isDoor())) {
    filter_slot = BuiltinMapCardSlots::kDoors;
  } else if (!norm_text.empty()) {
    filter_slot = BuiltinMapCardSlots::kText;
  } else if (is_container_item) {
    filter_slot = BuiltinMapCardSlots::kContainers;
  }

  MapCardInteraction interaction{
      .properties_target =
          Properties::PropertyTarget{
              .kind = Properties::PropertyTargetKind::Item,
              .pos = tile.getPosition(),
              .instance_id = item.getInstanceId(),
          },
      .item_server_id = sid,
      .item_client_id = item.getClientId(),
      .jump_destination = has_valid_teleport
                              ? std::optional<Domain::Position>(*dest)
                              : std::nullopt,
      .copy_name = card.title,
  };

  ctx.out_cards.push_back(MapCardEntry{
      .anchor = tile.getPosition(),
      .provider_id = TileAttributeCardProvider::kProviderId,
      .min_tier = MapCardZoomTier::Item,
      .sort_priority = TileAttributeCardProvider::kSortPriority,
      .filter_slot = filter_slot,
      .card = std::move(card),
      .interaction = std::move(interaction),
  });
}

} // namespace

bool TileAttributeCardProvider::isEnabled(
    const Domain::ChunkedMap & /*map*/, const ViewSettings &settings,
    const MapCardRuntimeFlags &flags) const noexcept {
  return settings.show_tooltips && !flags.show_as_minimap &&
         settings.map_card_filters.anyEnabledInRange(
             Core::Tooltips::BuiltinMapCardSlots::kItems,
             Core::Tooltips::BuiltinMapCardSlots::kDepots);
}

void TileAttributeCardProvider::collectChunk(
    const Domain::Chunk &chunk, const MapCardCollectContext &ctx) const {
  chunk.forEachTileWithCoords([&](const Domain::Tile *tile, int /*lx*/, int /*ly*/) {
    if (!tile) {
      return;
    }
    if (const Domain::Item *ground = tile->getGround()) {
      emitItemCard(*tile, *ground, true, ctx);
    }
    for (const auto &item_ptr : tile->getItems()) {
      if (item_ptr) {
        emitItemCard(*tile, *item_ptr, false, ctx);
      }
    }
  });
}

void TileAttributeCardProvider::collect(
    const MapCardCollectContext &ctx) const {
  for (const Domain::Chunk *chunk : ctx.visible_chunks) {
    if (chunk) {
      collectChunk(*chunk, ctx);
    }
  }
}

} // namespace MapEditor::Services::Tooltips
