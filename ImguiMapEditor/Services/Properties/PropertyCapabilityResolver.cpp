#include "Services/Properties/PropertyCapabilityResolver.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Tile.h"
#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor::Services::Properties::PropertyCapabilityResolver {

namespace {

inline constexpr size_t kMaxRotateCycleSteps = 8u;

[[nodiscard]] std::vector<uint16_t>
resolveRotateVariants(const Domain::Item &item, const Domain::ItemType *type,
                      const Domain::ItemDefinitionStore *store) {
  if (!type || !store || item.getServerId() == 0u ||
      item.getServerId() > 0xFFFFu || type->rotateTo == 0u) {
    return {};
  }

  std::vector<uint16_t> variants;
  variants.reserve(kMaxRotateCycleSteps);
  uint16_t cur = static_cast<uint16_t>(item.getServerId());

  for (size_t step = 0u; step < kMaxRotateCycleSteps && cur != 0u; ++step) {
    if (std::ranges::find(variants, cur) != variants.end()) {
      break;
    }
    const Domain::ItemType *cur_type = store->getItemTypeByServerId(cur);
    if (!cur_type) {
      break;
    }
    variants.push_back(cur);
    cur = cur_type->rotateTo;
  }

  if (variants.size() < 2u) {
    variants.clear();
  }
  return variants;
}

[[nodiscard]] bool isNonHouseDoorType(Brushes::DoorType type) noexcept {
  return type == Brushes::DoorType::Archway ||
         type == Brushes::DoorType::Window ||
         type == Brushes::DoorType::HatchWindow;
}

[[nodiscard]] bool resolveIsRealDoor(const Domain::Item &item,
                                     const Brushes::BrushRegistry *brushes) {
  if (!brushes || item.getServerId() == 0u || item.getServerId() > 0xFFFFu) {
    return true;
  }

  const uint16_t server_id = static_cast<uint16_t>(item.getServerId());
  if (const auto *wall_brush =
          Brushes::WallBrush::resolveWallBrushForItem(item, *brushes)) {
    if (const auto door_node = wall_brush->findDoorForItem(server_id)) {
      return !isNonHouseDoorType(door_node->type);
    }
  }

  // Fallback: check all registered WallBrushes for this item ID in case the
  // primary resolved brush was a WallDecoration or non-door wall brush.
  for (auto *brush : brushes->getBrushesForItem(server_id)) {
    const auto *wall_brush = Brushes::asBrush<Brushes::WallBrush>(brush);
    if (!wall_brush ||
        wall_brush->getType() == Brushes::BrushType::WallDecoration) {
      continue;
    }
    if (const auto door_node = wall_brush->findDoorForItem(server_id)) {
      return !isNonHouseDoorType(door_node->type);
    }
  }

  return true;
}

[[nodiscard]] Domain::EffectiveFormatRules
resolveRulesFromLegacyMapVersion(
    const Domain::ChunkedMap::MapVersion &version) noexcept {
  Domain::MapFormatProfile profile{};
  const Domain::OtbmVersion otbm =
      Domain::otbmVersionFromRaw(version.otbm_version);
  profile.otbm_version = otbm;

  const bool looks_canary =
      otbm == Domain::OtbmVersion::V5 || otbm == Domain::OtbmVersion::V6 ||
      version.items_major_version >= 4u ||
      (version.items_major_version == 0u && version.items_minor_version == 0u &&
       version.client_version >= 1200u);

  if (looks_canary) {
    profile.server_family = Domain::ServerFamily::Canary;
    profile.fluid_mapping = Domain::FluidMapping::Canary;
    // Without an explicit MapFormatProfile, V5 defaults to strict mode
    // (matching legacy MapVersion-only callers), while V3/V4/V6 enable
    // AttributeMap (128).
    profile.use_attribute_map = (otbm != Domain::OtbmVersion::V5);
    return Domain::resolveFormatRules(profile, nullptr,
                                      version.items_major_version,
                                      version.items_minor_version);
  }

  profile.server_family = Domain::ServerFamily::Tfs;
  profile.fluid_mapping = Domain::FluidMapping::Tfs;
  if (version.client_version > 0u) {
    Domain::ClientVersion synthetic_client;
    synthetic_client.setVersion(version.client_version);
    synthetic_client.setDataSource(Domain::ItemDataSource::OTB);
    synthetic_client.setOtbMajor(version.items_major_version);
    synthetic_client.setOtbVersion(version.items_minor_version);
    return Domain::resolveFormatRules(profile, &synthetic_client,
                                      version.items_major_version,
                                      version.items_minor_version);
  }
  return Domain::resolveFormatRules(profile, nullptr,
                                    version.items_major_version,
                                    version.items_minor_version);
}

} // namespace

ItemPropertyCapabilities resolveItemCapabilities(
    const Domain::Item &item, const Domain::Tile *tile,
    const Domain::ItemDefinitionStore *store,
    const Domain::EffectiveFormatRules &rules,
    const Brushes::BrushRegistry *brushes) {
  const Domain::ItemType *type = item.getType();
  if (!type && store) {
    type = store->getItemTypeByServerId(item.getServerId());
  }

  ItemPropertyCapabilities caps{};

  caps.is_splash = type != nullptr && type->isSplash();
  caps.is_fluid_container = type != nullptr && type->isFluidContainer();
  const bool is_fluid_or_splash = caps.isFluidOrSplash();

  caps.is_client_charged =
      type != nullptr && type->hasFlag(Domain::ItemFlag::ClientCharges);
  caps.is_extra_charged = type != nullptr && type->extra_chargeable;
  caps.has_charges =
      (type != nullptr && type->hasCharges()) || item.getCharges() > 0u;
  caps.is_stackable =
      type != nullptr && type->isStackable() && !is_fluid_or_splash;

  if (caps.is_extra_charged) {
    caps.max_count_or_charges = kMaxExtraCharges;
  } else if (caps.is_client_charged) {
    caps.max_count_or_charges = kMaxClientCharges;
  } else {
    caps.max_count_or_charges = kMaxStackCount;
  }

  caps.is_depot = (type != nullptr && type->isDepot()) || item.getDepotId() > 0u;

  const uint16_t raw_volume = type ? type->containerSize() : 0u;
  const uint16_t child_count = static_cast<uint16_t>(
      std::min<size_t>(item.getContainerItems().size(), 0xFFFFu));
  caps.is_container =
      (type != nullptr &&
       (type->isContainer() || (type->isDepot() && raw_volume > 0u))) ||
      child_count > 0u;
  if (caps.is_container) {
    if (raw_volume > 0u) {
      caps.container_volume = std::max(raw_volume, child_count);
    } else if (!type) {
      caps.container_volume =
          std::max(kDefaultUnknownContainerVolume, child_count);
    } else {
      caps.container_volume = child_count;
    }
  }

  caps.is_door = (type != nullptr && type->isDoor()) || item.getDoorId() > 0u;
  if (caps.is_door) {
    caps.is_real_door = resolveIsRealDoor(item, brushes);
    caps.door_id_editable =
        caps.is_real_door && tile != nullptr && tile->isHouseTile();
  }

  caps.is_teleport = (type != nullptr && type->isTeleport()) ||
                     item.getTeleportDestination() != nullptr;

  caps.can_read_text = type != nullptr && type->isReadable();
  caps.can_write_text = type != nullptr && type->isWriteable();
  caps.writable_once = type != nullptr && type->isWriteOnce();
  caps.allow_dist_read = type != nullptr && type->allowDistRead();
  caps.shows_text_section = caps.can_read_text || caps.can_write_text ||
                            caps.writable_once || caps.allow_dist_read ||
                            !item.getText().empty();
  caps.max_text_len = type != nullptr ? type->maxTextLen : 0u;

  caps.fluid_mapping = rules.fluid_mapping;
  caps.default_podium_direction = rules.default_podium_direction;
  caps.podium_supports_look_type_ex = rules.podium_supports_look_type_ex;

  caps.classification = type != nullptr ? type->classification : 0u;
  const bool item_tier_eligible =
      (type != nullptr &&
       (type->classification > 0u || type->isWeapon() || type->isArmor())) ||
      item.getTier() > 0u;
  const bool format_can_encode_tier =
      rules.allowsItemAttr(Domain::ItemAttrMask::Tier) ||
      (rules.encode_tier_in_attribute_map &&
       rules.allowsItemAttr(Domain::ItemAttrMask::AttributeMap));
  caps.supports_tier = rules.supports_classification_tiers &&
                       format_can_encode_tier && item_tier_eligible;
  caps.tier_omitted_by_format =
      item_tier_eligible && !caps.supports_tier &&
      (rules.supports_classification_tiers ||
       (rules.server_family == Domain::ServerFamily::Canary &&
        !format_can_encode_tier));

  const bool raw_is_podium =
      (type != nullptr && type->isPodium()) || item.hasPodiumOutfit();
  const bool format_supports_podium =
      rules.podium_encoding != Domain::PodiumWireEncoding::None;
  caps.is_podium = raw_is_podium && format_supports_podium;
  caps.podium_omitted_by_format = raw_is_podium && !format_supports_podium;
  if (caps.podium_omitted_by_format) {
    if (rules.server_family == Domain::ServerFamily::Canary) {
      caps.podium_omitted_reason =
          "Podium outfit data requires AttributeMap (128), which is disabled "
          "in strict Canary/Crystal mode.";
    } else if (rules.server_family == Domain::ServerFamily::Srv) {
      caps.podium_omitted_reason =
          "Podium outfit data is not supported by SRV format.";
    } else {
      caps.podium_omitted_reason =
          "Podium outfit data requires TFS client 10.97 or newer.";
    }
  }

  caps.rotate_variants = resolveRotateVariants(item, type, store);

  return caps;
}

ItemPropertyCapabilities resolveItemCapabilities(
    const Domain::Item &item, const Domain::Tile *tile,
    const Domain::ItemDefinitionStore *store, const Domain::ChunkedMap &map,
    const Brushes::BrushRegistry *brushes,
    const Domain::ClientVersion *client) {
  const auto &version = map.getVersion();
  const Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      map.getFormatProfile(), client, version.items_major_version,
      version.items_minor_version);
  return resolveItemCapabilities(item, tile, store, rules, brushes);
}

ItemPropertyCapabilities resolveItemCapabilities(
    const Domain::Item &item, const Domain::Tile *tile,
    const Domain::ItemDefinitionStore *store,
    const Domain::ChunkedMap::MapVersion &version,
    const Brushes::BrushRegistry *brushes) {
  const Domain::EffectiveFormatRules rules =
      resolveRulesFromLegacyMapVersion(version);
  return resolveItemCapabilities(item, tile, store, rules, brushes);
}

std::string_view
resolveModalDisplayTitle(const ItemPropertyCapabilities &caps) noexcept {
  if (caps.is_podium) {
    return "Podium Properties";
  }
  if (caps.is_depot) {
    return "Depot Properties";
  }
  if (caps.is_container) {
    return "Container Properties";
  }
  if (caps.shows_text_section) {
    return "Writeable Properties";
  }
  if (caps.isFluidOrSplash()) {
    return "Splash Properties";
  }
  if (caps.is_door) {
    return "Door Properties";
  }
  if (caps.is_teleport) {
    return "Teleport Properties";
  }
  return "Item Properties";
}

} // namespace MapEditor::Services::Properties::PropertyCapabilityResolver
