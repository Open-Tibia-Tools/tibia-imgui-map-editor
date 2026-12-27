#include "Services/Map/MapParityRules.h"

#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "IO/Otbm/OtbmItemAttrCodec.h"
#include "Services/Map/MapCleanupService.h"
#include <format>
#include <limits>
#include <variant>

namespace MapEditor::Services::MapParityRules {
namespace {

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

  // transformDeEquipTo & Canary strict clientId == 0
  if (type != nullptr) {
    if (rules.warns_on_deequip_transforms && type->transform_de_equip_to != 0u) {
      out.push_back(ParityIssue{
          .rule = ParityRuleId::DeEquipTransformItem,
          .severity = ParitySeverity::Warning,
          .position = pos,
          .entity_id = sid,
          .message = std::format(
              "Item {} has transformDeEquipTo={} and is rewritten by server on load.",
              sid, type->transform_de_equip_to),
          .can_auto_fix = false,
      });
    }
    if (rules.hides_zero_client_id_items && type->client_id == 0u) {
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
}

bool isMirroredAttributeMapKey(std::string_view key) noexcept {
  return key == "serverId" || key == "aid" || key == "uid" || key == "text" ||
         key == "desc" || key == "tier" || key == "charges";
}

bool isCanaryStringAttributeMapKey(std::string_view key) noexcept {
  return key == "name" || key == "article" || key == "plural" ||
         key == "writer";
}

void checkCanaryAttributeMapSafety(const Domain::Item &item,
                                   const Domain::Position &pos,
                                   const Domain::EffectiveFormatRules &rules,
                                   std::vector<ParityIssue> &out) {
  const uint32_t sid = item.getServerId();

  // Only flag aid/uid when OtbmItemAttrCodec::resolvePreservedInt32 will
  // actually emit an out-of-range integer into AttributeMap (128).
  if (const auto aid = IO::OtbmItemAttrCodec::resolvePreservedInt32(
          item, "aid", item.getActionId(), 0xFFFF);
      aid && (*aid < 0 || *aid > 0xFFFF)) {
    out.push_back(ParityIssue{
        .rule = ParityRuleId::CanaryAttributeMapUnsafe,
        .severity = ParitySeverity::Error,
        .position = pos,
        .entity_id = sid,
        .message = std::format(
            "Item {} AttributeMap 'aid' ({}) is out of 0..65535 range (aborts Canary load).",
            sid, *aid),
        .can_auto_fix = false,
    });
  }
  if (const auto uid = IO::OtbmItemAttrCodec::resolvePreservedInt32(
          item, "uid", item.getUniqueId(), 0xFFFF);
      uid && (*uid < 0 || *uid > 0xFFFF)) {
    out.push_back(ParityIssue{
        .rule = ParityRuleId::CanaryAttributeMapUnsafe,
        .severity = ParitySeverity::Error,
        .position = pos,
        .entity_id = sid,
        .message = std::format(
            "Item {} AttributeMap 'uid' ({}) is out of 0..65535 range (aborts Canary load).",
            sid, *uid),
        .can_auto_fix = false,
    });
  }

  for (const auto &[key, val] : item.getGenericAttributes()) {
    if (isMirroredAttributeMapKey(key) || hasCustomAttrRuleForKey(rules, key)) {
      continue;
    }

    if (key.empty() || key.starts_with("__world.")) {
      out.push_back(ParityIssue{
          .rule = ParityRuleId::CanaryAttributeMapUnsafe,
          .severity = ParitySeverity::Error,
          .position = pos,
          .entity_id = sid,
          .message = std::format(
              "Item {} AttributeMap has reserved/empty custom key '{}' (aborts Canary load).",
              sid, key.empty() ? "<empty>" : key),
          .can_auto_fix = false,
      });
    } else if (isCanaryStringAttributeMapKey(key)) {
      if (!std::holds_alternative<std::string>(val)) {
        out.push_back(ParityIssue{
            .rule = ParityRuleId::CanaryAttributeMapUnsafe,
            .severity = ParitySeverity::Error,
            .position = pos,
            .entity_id = sid,
            .message = std::format(
                "Item {} AttributeMap '{}' requires a string value (aborts Canary load).",
                sid, key),
            .can_auto_fix = false,
        });
      }
    } else if (key == "date") {
      const auto *v = std::get_if<int64_t>(&val);
      if (!v || *v < std::numeric_limits<int32_t>::min() ||
          *v > std::numeric_limits<int32_t>::max()) {
        out.push_back(ParityIssue{
            .rule = ParityRuleId::CanaryAttributeMapUnsafe,
            .severity = ParitySeverity::Error,
            .position = pos,
            .entity_id = sid,
            .message = std::format(
                "Item {} AttributeMap 'date' requires a 32-bit integer value (aborts Canary load).",
                sid),
            .can_auto_fix = false,
        });
      }
    } else if (key == "subtype") {
      const auto *v = std::get_if<int64_t>(&val);
      if (!v || *v < 0 || *v > 0xFFFF) {
        out.push_back(ParityIssue{
            .rule = ParityRuleId::CanaryAttributeMapUnsafe,
            .severity = ParitySeverity::Error,
            .position = pos,
            .entity_id = sid,
            .message = std::format(
                "Item {} AttributeMap 'subtype' is out of 0..65535 range (aborts Canary load).",
                sid),
            .can_auto_fix = false,
        });
      }
    }

    inspectStringConstraints(key, "Item custom attribute key", rules, pos, sid,
                             out);
    if (const auto *s = std::get_if<std::string>(&val)) {
      inspectStringConstraints(*s, "Item custom attribute", rules, pos, sid,
                               out);
    }
  }
}

void checkItemAttributeCompatibility(const Domain::Item &item,
                                     const Domain::Position &pos,
                                     const Domain::MapFormatProfile &profile,
                                     const Domain::EffectiveFormatRules &rules,
                                     std::vector<ParityIssue> &out) {
  const uint32_t sid = item.getServerId();
  const bool allows_attr_map =
      rules.allowsItemAttr(Domain::ItemAttrMask::AttributeMap);

  if (sid > 0xFFFFu && !allows_attr_map) {
    out.push_back(ParityIssue{
        .rule = ParityRuleId::IncompatibleItemAttributes,
        .severity = ParitySeverity::Error,
        .position = pos,
        .entity_id = sid,
        .message = std::format(
            "Item serverId {} exceeds 65535 and cannot be encoded without AttributeMap (128).",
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
            "Item {} description is ignored/omitted under current format (enable AttributeMap 128 for Canary).",
            sid),
        .can_auto_fix = false,
    });
  }

  if (item.hasPodiumOutfit()) {
    const Domain::PodiumData *podium = item.getPodiumData();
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
    } else if (podium && podium->look_type_ex > 0u &&
               !rules.podium_supports_look_type_ex) {
      out.push_back(ParityIssue{
          .rule = ParityRuleId::IncompatibleItemAttributes,
          .severity = ParitySeverity::Warning,
          .position = pos,
          .entity_id = sid,
          .message = std::format(
              "Podium item {} LookTypeEx ({}) is not supported by OTBM attr 40.",
              sid, podium->look_type_ex),
          .can_auto_fix = false,
      });
    }
  }

  if (hasPreservedNonZeroTier(item) &&
      !rules.allowsItemAttr(Domain::ItemAttrMask::Tier) &&
      !(rules.encode_tier_in_attribute_map && allows_attr_map)) {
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

  if (item.hasExtendedAttributes()) {
    if (hasLossyGenericAttrs(item, rules)) {
      out.push_back(ParityIssue{
          .rule = ParityRuleId::IncompatibleItemAttributes,
          .severity = ParitySeverity::Warning,
          .position = pos,
          .entity_id = sid,
          .message = std::format(
              "Item {} custom generic attributes will be omitted without AttributeMap (128).",
              sid),
          .can_auto_fix = false,
      });
    } else if (allows_attr_map && !item.getGenericAttributes().empty()) {
      checkCanaryAttributeMapSafety(item, pos, rules, out);
    }

    if (hasLossyOpaqueAttrs(item, rules)) {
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

bool hasCustomAttrRuleForKey(const Domain::EffectiveFormatRules &rules,
                             std::string_view key) noexcept {
  if (key.empty()) {
    return false;
  }
  for (const auto &rule : rules.custom_native_attrs) {
    if (rule.generic_key == key) {
      return true;
    }
  }
  return false;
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

bool hasPreservedNonZeroTier(const Domain::Item &item) noexcept {
  if (item.getTier() > 0u) {
    return true;
  }
  if (const auto *attr = item.getGenericAttribute("tier")) {
    if (const auto *v = std::get_if<int64_t>(attr)) {
      return *v != 0;
    }
  }
  return false;
}

bool hasLossyGenericAttrs(const Domain::Item &item,
                          const Domain::EffectiveFormatRules &rules) noexcept {
  if (rules.allowsItemAttr(Domain::ItemAttrMask::AttributeMap) ||
      !item.hasExtendedAttributes()) {
    return false;
  }
  for (const auto &[key, val] : item.getGenericAttributes()) {
    if (hasCustomAttrRuleForKey(rules, key) || key == "serverId" ||
        key == "text" || key == "desc" || key == "tier") {
      continue;
    }
    if (key == "aid" || key == "uid" || key == "charges") {
      if (const auto *v = std::get_if<int64_t>(&val);
          v && (*v < 0 || *v > 0xFFFF)) {
        return true;
      }
      continue;
    }
    return true;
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
  const bool canary_desc_discarded =
      (Domain::isProtobufServerFamily(profile.server_family) &&
       !rules.encode_desc_in_attribute_map);
  const bool desc_disallowed =
      !rules.allowsItemAttr(Domain::ItemAttrMask::Desc) &&
      !(rules.encode_desc_in_attribute_map &&
        rules.allowsItemAttr(Domain::ItemAttrMask::AttributeMap));
  return canary_desc_discarded || desc_disallowed;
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
        .can_auto_fix = false,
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
        .can_auto_fix = false,
    });
  }
  if (rules.warns_on_non_utf8_0xfd && hasRaw0xFdTo0xFf(value)) {
    out.push_back(ParityIssue{
        .rule = ParityRuleId::UnsafeStringBytes,
        .severity = ParitySeverity::Warning,
        .position = pos,
        .entity_id = entity_id,
        .message = std::format(
            "{} contains raw 0xFD..0xFF byte(s) not unescaped by {} parser.",
            label, Domain::serverFamilyDisplayName(rules.server_family)),
        .can_auto_fix = false,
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

  // Tile visible thing cap (ground + items + creature)
  const size_t visible_things =
      (tile.hasGround() ? 1u : 0u) + tile.getItemCount() +
      (tile.hasCreature() ? 1u : 0u);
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
  if (const Domain::Creature *creature = tile.getCreature()) {
    if (creature->spawn_time < rules.min_spawn_time_sec) {
      out.push_back(ParityIssue{
          .rule = ParityRuleId::SpawnTimeBelowMinimum,
          .severity = ParitySeverity::Error,
          .position = pos,
          .entity_id = 0u,
          .message = std::format(
              "Creature '{}' has spawntime {}s below {} minimum ({}s).",
              creature->name, creature->spawn_time,
              Domain::serverFamilyDisplayName(rules.server_family),
              rules.min_spawn_time_sec),
          .can_auto_fix = true,
      });
    }
    for (const auto &alt : creature->alternatives) {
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
  }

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
