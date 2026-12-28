#include "Services/Map/MapParityRules.h"

#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/Map/MapCleanupService.h"
#include <format>

namespace MapEditor::Services::MapParityRules {
namespace {

// Exact Item::CreateItem rewrite rules per server family/version.
[[nodiscard]] uint32_t resolveServerCreateItemRewrite(
    uint32_t sid, const Domain::ItemType *type,
    const Domain::EffectiveFormatRules &rules) noexcept {
  if (rules.server_family == Domain::ServerFamily::Tfs) {
    // 7 PvP magic fields / walls rewritten in Item::CreateItem(PropStream&)
    switch (sid) {
    case 1487u: return 1492u; // FIREFIELD_PVP_FULL -> PERSISTENT_FULL
    case 1488u: return 1493u; // FIREFIELD_PVP_MEDIUM -> PERSISTENT_MEDIUM
    case 1489u: return 1494u; // FIREFIELD_PVP_SMALL -> PERSISTENT_SMALL
    case 1490u: return 1496u; // POISONFIELD_PVP -> PERSISTENT
    case 1491u: return 1495u; // ENERGYFIELD_PVP -> PERSISTENT
    case 1497u: return 1498u; // MAGICWALL -> PERSISTENT
    case 1499u: return 2721u; // WILDGROWTH -> PERSISTENT
    case 2640u: return 6132u; // soft boots -> worn
    case 6301u: return 6300u; // death ring -> inactive
    case 18528u: return rules.warns_on_deequip_transforms ? 18408u : 0u; // prismatic ring (10.97+)
    default: break;
    }
    if (sid >= 2202u && sid <= 2206u) return sid - 37u; // magic rings
    if (sid >= 2210u && sid <= 2212u) return sid - 3u;  // magic rings
    if (sid == 2215u || sid == 2216u) return sid - 2u;  // magic rings
    return 0u;
  }

  if (Domain::isProtobufServerFamily(rules.server_family)) {
    // 7 PvP magic fields / walls rewritten in Canary/Crystal Item::CreateItem
    switch (sid) {
    case 2118u: return 2123u; // FIREFIELD_PVP_FULL -> PERSISTENT_FULL
    case 2119u: return 2124u; // FIREFIELD_PVP_MEDIUM -> PERSISTENT_MEDIUM
    case 2120u: return 2125u; // FIREFIELD_PVP_SMALL -> PERSISTENT_SMALL
    case 105u:  return 2121u; // POISONFIELD_PVP -> PERSISTENT
    case 2122u: return 2126u; // ENERGYFIELD_PVP -> PERSISTENT
    case 2128u: return 2129u; // MAGICWALL -> PERSISTENT
    case 2130u: return 3635u; // WILDGROWTH -> PERSISTENT
    case 25757u: return 35901u; // ITEM_OLD_DIAMOND_ARROW -> ITEM_DIAMOND_ARROW
    default: break;
    }
    if (rules.warns_on_deequip_transforms && type != nullptr &&
        type->transform_de_equip_to != 0u && type->decayDuration > 0u &&
        type->decayTo == type->transform_de_equip_to) {
      return type->transform_de_equip_to;
    }
  }
  return 0u;
}

void checkItemIdentityAndCatalog(const Domain::Item &item,
                                 const Domain::ItemType *type,
                                 const Domain::Position &pos,
                                 bool is_stacked_item, bool is_house_tile,
                                 uint16_t depth, bool catalog_available,
                                 const Domain::EffectiveFormatRules &rules,
                                 std::vector<ParityIssue> &out) {
  const uint32_t sid = item.getServerId();

  // Invalid / unregistered item ID or duplicate ground in Tile::items_
  if (item.isInvalidOtbmItem() || (catalog_available && type == nullptr)) {
    out.push_back(ParityIssue{
        .rule = ParityRuleId::InvalidItemId,
        .severity = ParitySeverity::Error,
        .position = pos,
        .entity_id = sid,
        .message = std::format("Item ID {} is not registered in loaded catalog.",
                               sid),
        .can_auto_fix = false,
    });
  } else if (is_stacked_item && depth == 0u && type != nullptr &&
             type->isGround()) {
    out.push_back(ParityIssue{
        .rule = ParityRuleId::DuplicateGroundItem,
        .severity = ParitySeverity::Warning,
        .position = pos,
        .entity_id = sid,
        .message = std::format(
            "Ground item {} is stacked in tile items; servers keep only a single ground.",
            sid),
        .can_auto_fix = false,
    });
  }

  // ItemGroup::Deprecated under TFS / SRV
  if (rules.toRenderParityFlags().disallow_deprecated_items &&
      MapCleanupService::isItemDeprecated(type)) {
    out.push_back(ParityIssue{
        .rule = ParityRuleId::DeprecatedItem,
        .severity = ParitySeverity::Error,
        .position = pos,
        .entity_id = sid,
        .message = std::format(
            "Item {} belongs to ItemGroup::Deprecated and aborts map load on {}.",
            sid, Domain::serverFamilyDisplayName(rules.server_family)),
        .can_auto_fix = true,
    });
  }

  // Server-dropped items on HOUSETILE (both ground-slot and top-level stacked items)
  if (is_house_tile && depth == 0u &&
      MapCleanupService::isItemDroppedOnHouseTile(type, rules.house_policy)) {
    const char *reason = (type && type->isBed())          ? "bed"
                         : (type && type->isTrashHolder()) ? "trash holder"
                                                           : "movable item";
    out.push_back(ParityIssue{
        .rule = ParityRuleId::HouseTileDroppedItem,
        .severity = ParitySeverity::Warning,
        .position = pos,
        .entity_id = sid,
        .message = std::format(
            "House tile contains {} (ID {}) which {} silently drops on load.",
            reason, sid, Domain::serverFamilyDisplayName(rules.server_family)),
        .can_auto_fix = true,
    });
  }

  // Item::CreateItem server rewrites (PvP fields, active rings, old diamond arrow) & Canary strict clientId == 0
  if (const uint32_t rewrite_target =
          resolveServerCreateItemRewrite(sid, type, rules);
      rewrite_target != 0u) {
    out.push_back(ParityIssue{
        .rule = ParityRuleId::DeEquipTransformItem,
        .severity = ParitySeverity::Warning,
        .position = pos,
        .entity_id = sid,
        .message = std::format(
            "Item {} is rewritten to {} by {} Item::CreateItem on map load.",
            sid, rewrite_target,
            Domain::serverFamilyDisplayName(rules.server_family)),
        .can_auto_fix = false,
    });
  }
  if (type != nullptr && rules.hides_zero_client_id_items &&
      type->client_id == 0u) {
    out.push_back(ParityIssue{
        .rule = ParityRuleId::ZeroClientIdItem,
        .severity = ParitySeverity::Warning,
        .position = pos,
        .entity_id = sid,
        .message = std::format(
            "Item {} has clientId=0 and is skipped on the network under Canary strict mode.",
            sid),
        .can_auto_fix = false,
    });
  }
}

void checkItemAttributeCompatibility(const Domain::Item &item,
                                     const Domain::Position &pos,
                                     const Domain::MapFormatProfile &profile,
                                     const Domain::EffectiveFormatRules &rules,
                                     std::vector<ParityIssue> &out) {
  const uint32_t sid = item.getServerId();

  if (sid > 0xFFFFu) {
    out.push_back(ParityIssue{
        .rule = ParityRuleId::IncompatibleItemAttributes,
        .severity = ParitySeverity::Error,
        .position = pos,
        .entity_id = sid,
        .message = std::format(
            "Item serverId {} exceeds 65535 (OTBM u16 wire limit).",
            sid),
        .can_auto_fix = false,
    });
  }

  if (isItemDescriptionLossy(item, profile, rules)) {
    out.push_back(ParityIssue{
        .rule = ParityRuleId::IncompatibleItemAttributes,
        .severity = ParitySeverity::Warning,
        .position = pos,
        .entity_id = sid,
        .message = std::format(
            "Item {} description is ignored/omitted under current target format.",
            sid),
        .can_auto_fix = false,
    });
  }

  if (item.hasPodiumOutfit()) {
    if (rules.podium_encoding == Domain::PodiumWireEncoding::None) {
      out.push_back(ParityIssue{
          .rule = ParityRuleId::IncompatibleItemAttributes,
          .severity = ParitySeverity::Warning,
          .position = pos,
          .entity_id = sid,
          .message = std::format(
              "Podium item {} outfit data will be omitted under current target format.",
              sid),
          .can_auto_fix = false,
      });
    } else if (rules.server_family == Domain::ServerFamily::Tfs) {
      // Stock TFS 1.4/ZONES skip attr 40; TFS 1.2 aborts map load.
      out.push_back(ParityIssue{
          .rule = ParityRuleId::IncompatibleItemAttributes,
          .severity = ParitySeverity::Warning,
          .position = pos,
          .entity_id = sid,
          .message = std::format(
              "Podium item {} outfit (OTBM attr 40) is skipped by stock TFS 1.4/ZONES and aborts map load on TFS 1.2 unless patched.",
              sid),
          .can_auto_fix = false,
      });
    }
  }

  if (item.getTier() > 0u) {
    if (!rules.allowsItemAttr(Domain::ItemAttrMask::Tier)) {
      out.push_back(ParityIssue{
          .rule = ParityRuleId::IncompatibleItemAttributes,
          .severity = ParitySeverity::Warning,
          .position = pos,
          .entity_id = sid,
          .message = std::format(
              "Item {} classification tier will be omitted under current target format.",
              sid),
          .can_auto_fix = false,
      });
    } else if (rules.server_family == Domain::ServerFamily::Tfs) {
      // Stock TFS 1.4/ZONES skip attr 41; TFS 1.2 aborts map load.
      out.push_back(ParityIssue{
          .rule = ParityRuleId::IncompatibleItemAttributes,
          .severity = ParitySeverity::Warning,
          .position = pos,
          .entity_id = sid,
          .message = std::format(
              "Item {} tier (OTBM attr 41) is skipped by stock TFS 1.4/ZONES and aborts map load on TFS 1.2 unless patched.",
              sid),
          .can_auto_fix = false,
      });
    }
  }

  if (item.getDuration() > 0u &&
      !rules.allowsItemAttr(Domain::ItemAttrMask::Duration)) {
    out.push_back(ParityIssue{
        .rule = ParityRuleId::IncompatibleItemAttributes,
        .severity = ParitySeverity::Warning,
        .position = pos,
        .entity_id = sid,
        .message = std::format(
            "Item {} Duration ({} ms) will be omitted under {}.",
            sid, item.getDuration(),
            Domain::serverFamilyDisplayName(rules.server_family)),
        .can_auto_fix = false,
    });
  }

  if (item.hasExtendedAttributes() && hasLossyOpaqueAttrs(item, rules)) {
    out.push_back(ParityIssue{
        .rule = ParityRuleId::IncompatibleItemAttributes,
        .severity = ParitySeverity::Warning,
        .position = pos,
        .entity_id = sid,
        .message = std::format(
            "Item {} opaque OTBM attributes will be omitted under {}.",
            sid, Domain::serverFamilyDisplayName(rules.server_family)),
        .can_auto_fix = false,
    });
  }
}

void inspectItemTree(const Domain::Item &item, const Domain::Position &pos,
                     bool is_stacked_item, bool is_house_tile,
                     const Domain::MapFormatProfile &profile,
                     const Domain::EffectiveFormatRules &rules,
                     const Domain::ItemDefinitionStore *catalog,
                     bool catalog_available, std::vector<ParityIssue> &out,
                     uint16_t depth = 0u) {
  if (depth >= kMaxContainerDepth) {
    return;
  }

  const Domain::ItemType *type =
      resolveItemType(item, catalog, catalog_available);
  checkItemIdentityAndCatalog(item, type, pos, is_stacked_item, is_house_tile,
                              depth, catalog_available, rules, out);
  checkItemAttributeCompatibility(item, pos, profile, rules, out);

  const uint32_t sid = item.getServerId();
  inspectStringConstraints(item.getText(), "Item text", rules, pos, sid, out);
  inspectStringConstraints(item.getDescription(), "Item description", rules,
                           pos, sid, out);

  if (item.isContainer()) {
    for (const auto &child : item.getContainerItems()) {
      if (child) {
        inspectItemTree(*child, pos, false, false, profile, rules, catalog,
                        catalog_available, out,
                        static_cast<uint16_t>(depth + 1u));
      }
    }
  }
}

} // namespace

bool hasRaw0xFdTo0xFf(std::string_view value) noexcept {
  for (char c : value) {
    if (static_cast<uint8_t>(c) >= 0xFDu) {
      return true;
    }
  }
  return false;
}

const Domain::ItemType *
resolveItemType(const Domain::Item &item,
                const Domain::ItemDefinitionStore *catalog,
                bool catalog_available) noexcept {
  if (catalog_available && catalog) {
    return catalog->getItemTypeByServerId(item.getServerId());
  }
  return item.getType();
}

bool hasCustomAttrRuleForWireId(const Domain::EffectiveFormatRules &rules,
                                uint8_t wire_id) noexcept {
  for (const auto &rule : rules.custom_native_attrs) {
    if (rule.wire_id == wire_id) {
      return true;
    }
  }
  return false;
}

bool hasLossyOpaqueAttrs(const Domain::Item &item,
                         const Domain::EffectiveFormatRules &rules) noexcept {
  if (rules.allowsItemAttr(Domain::ItemAttrMask::OpaqueUnknown) ||
      !item.hasOpaqueAttributes()) {
    return false;
  }
  for (const auto &oa : item.getOpaqueAttributes()) {
    if (!hasCustomAttrRuleForWireId(rules, oa.attributeId)) {
      return true;
    }
  }
  return false;
}

bool isItemDescriptionLossy(
    const Domain::Item &item, const Domain::MapFormatProfile &profile,
    const Domain::EffectiveFormatRules &rules) noexcept {
  if (item.getDescription().empty()) {
    return false;
  }
  // Canary/Crystal consume OTBM_ATTR_DESC (7) without storing it on items.
  return Domain::isProtobufServerFamily(profile.server_family) ||
         !rules.allowsItemAttr(Domain::ItemAttrMask::Desc);
}

void inspectStringConstraints(std::string_view value, std::string_view label,
                              const Domain::EffectiveFormatRules &rules,
                              std::optional<Domain::Position> pos,
                              uint32_t entity_id,
                              std::vector<ParityIssue> &out) {
  if (value.empty()) {
    return;
  }
  if (value.size() > 0xFFFFu) {
    out.push_back(ParityIssue{
        .rule = ParityRuleId::OversizedString,
        .severity = ParitySeverity::Error,
        .position = pos,
        .entity_id = entity_id,
        .message = std::format("{} exceeds 65535-byte OTBM wire limit ({} bytes).",
                               label, value.size()),
        .can_auto_fix = true,
    });
  } else if (rules.max_string_bytes < 0xFFFFu &&
             value.size() >= rules.max_string_bytes) {
    out.push_back(ParityIssue{
        .rule = ParityRuleId::OversizedString,
        .severity = ParitySeverity::Error,
        .position = pos,
        .entity_id = entity_id,
        .message = std::format(
            "{} length ({} bytes) reaches or exceeds {} server limit ({} bytes).",
            label, value.size(),
            Domain::serverFamilyDisplayName(rules.server_family),
            rules.max_string_bytes),
        .can_auto_fix = true,
    });
  }
  if (rules.warns_on_non_utf8_0xfd && hasRaw0xFdTo0xFf(value)) {
    out.push_back(ParityIssue{
        .rule = ParityRuleId::UnsafeStringBytes,
        .severity = ParitySeverity::Error,
        .position = pos,
        .entity_id = entity_id,
        .message = std::format(
            "{} contains raw 0xFD..0xFF byte(s) not unescaped by {} parser.",
            label, Domain::serverFamilyDisplayName(rules.server_family)),
        .can_auto_fix = true,
    });
  }
}

void inspectTileParity(const Domain::Tile &tile, int16_t floor,
                       const Domain::MapFormatProfile &profile,
                       const Domain::EffectiveFormatRules &rules,
                       const Domain::ItemDefinitionStore *catalog,
                       bool catalog_available, std::vector<ParityIssue> &out) {
  const Domain::Position pos{tile.getX(), tile.getY(), floor};
  const bool is_house = tile.isHouseTile();

  // Flag-only tiles under Canary (flags/house with no ground and no items)
  if (Domain::hasFlag(rules.house_policy,
                      Domain::HouseTilePolicy::DropFlagOnlyTiles) &&
      MapCleanupService::isFlagOnlyTile(tile)) {
    out.push_back(ParityIssue{
        .rule = ParityRuleId::FlagOnlyTile,
        .severity = ParitySeverity::Warning,
        .position = pos,
        .entity_id = tile.getHouseId(),
        .message = "Flag/house tile has no ground and no items; Canary drops empty tiles on load.",
        .can_auto_fix = false,
    });
  }

  // Tile visible thing cap (ground + items + creatures)
  const size_t visible_things =
      (tile.hasGround() ? 1u : 0u) + tile.getItemCount() +
      static_cast<size_t>(tile.getCreatureCount());
  if (visible_things > static_cast<size_t>(rules.max_tile_visible_things)) {
    out.push_back(ParityIssue{
        .rule = ParityRuleId::TileStackOverflow,
        .severity = ParitySeverity::Warning,
        .position = pos,
        .entity_id = static_cast<uint32_t>(visible_things),
        .message = std::format(
            "Tile has {} visible things (exceeds MAX_STACKPOS={}); lower items will be clipped in game.",
            visible_things, rules.max_tile_visible_things),
        .can_auto_fix = false,
    });
  }

  // Spawn time below family minimum
  tile.forEachCreature([&](const Domain::Creature &creature) {
    if (creature.spawn_time < rules.min_spawn_time_sec) {
      out.push_back(ParityIssue{
          .rule = ParityRuleId::SpawnTimeBelowMinimum,
          .severity = ParitySeverity::Error,
          .position = pos,
          .entity_id = 0u,
          .message = std::format(
              "Creature '{}' has spawntime {}s below {} minimum ({}s).",
              creature.name, creature.spawn_time,
              Domain::serverFamilyDisplayName(rules.server_family),
              rules.min_spawn_time_sec),
          .can_auto_fix = true,
      });
    }
    for (const auto &alt : creature.alternatives) {
      if (alt.spawn_time < rules.min_spawn_time_sec) {
        out.push_back(ParityIssue{
            .rule = ParityRuleId::SpawnTimeBelowMinimum,
            .severity = ParitySeverity::Error,
            .position = pos,
            .entity_id = 0u,
            .message = std::format(
                "Creature alternative '{}' has spawntime {}s below {} minimum ({}s).",
                alt.name, alt.spawn_time,
                Domain::serverFamilyDisplayName(rules.server_family),
                rules.min_spawn_time_sec),
            .can_auto_fix = true,
        });
      }
    }
  });

  // Item checks on ground & stacked items (including nested containers)
  if (const Domain::Item *ground = tile.getGround()) {
    inspectItemTree(*ground, pos, false, is_house, profile, rules, catalog,
                    catalog_available, out);
  }
  for (const auto &item : tile.getItems()) {
    if (item) {
      inspectItemTree(*item, pos, true, is_house, profile, rules, catalog,
                      catalog_available, out);
    }
  }
}

} // namespace MapEditor::Services::MapParityRules
