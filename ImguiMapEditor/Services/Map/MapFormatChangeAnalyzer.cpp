#include "Services/Map/MapFormatChangeAnalyzer.h"

#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapParityRules.h"
#include <format>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace MapEditor::Services {
namespace {

[[nodiscard]] std::string_view
fluidMappingName(Domain::FluidMapping mapping) noexcept {
  switch (mapping) {
  case Domain::FluidMapping::Tfs:    return "TFS";
  case Domain::FluidMapping::Canary: return "Canary";
  case Domain::FluidMapping::Srv:    return "SRV";
  }
  return "TFS";
}

struct ItemScanContext {
  const Domain::ItemDefinitionStore *catalog = nullptr;
  bool catalog_available = false;
  const Domain::MapFormatProfile &current_profile;
  const Domain::MapFormatProfile &proposed_profile;
  const Domain::EffectiveFormatRules &next_rules;
  const std::unordered_set<uint32_t> &ambiguous_client_ids;
  FormatChangeAnalysis &out;
};

void inspectItemForFormatChange(const Domain::Item &item,
                                const ItemScanContext &ctx,
                                uint16_t depth = 0u) {
  if (depth >= MapParityRules::kMaxContainerDepth) {
    return;
  }

  const Domain::ItemType *type =
      MapParityRules::resolveItemType(item, ctx.catalog, ctx.catalog_available);
  const auto &rules = ctx.next_rules;

  if (ctx.out.fluid_mapping_changed && type &&
      (type->isFluidContainer() || type->isSplash())) {
    const uint16_t subtype = item.getSubtype();
    if (subtype != Domain::LIQUID_NONE &&
        Domain::translateFluidId(subtype, ctx.current_profile.fluid_mapping,
                                 ctx.proposed_profile.fluid_mapping) != subtype) {
      ctx.out.fluid_item_count++;
    }
  }

  if (item.getServerId() > 0xFFFFu &&
      !rules.allowsItemAttr(Domain::ItemAttrMask::AttributeMap)) {
    ctx.out.lossy_server_id_overflow_count++;
  }

  if (MapParityRules::isItemDescriptionLossy(item, ctx.proposed_profile, rules)) {
    ctx.out.lossy_desc_count++;
  }

  if (item.hasPodiumOutfit()) {
    const Domain::PodiumData *podium = item.getPodiumData();
    const bool podium_omitted =
        rules.podium_encoding == Domain::PodiumWireEncoding::None;
    const bool look_type_ex_lost =
        podium != nullptr && podium->look_type_ex > 0u &&
        !rules.podium_supports_look_type_ex;
    if (podium_omitted || look_type_ex_lost) {
      ctx.out.lossy_podium_count++;
    }
  }

  if (MapParityRules::hasPreservedNonZeroTier(item) &&
      !rules.allowsItemAttr(Domain::ItemAttrMask::Tier) &&
      !(rules.encode_tier_in_attribute_map &&
        rules.allowsItemAttr(Domain::ItemAttrMask::AttributeMap))) {
    ctx.out.lossy_tier_count++;
  }

  if (item.getDuration() > 0u &&
      !rules.allowsItemAttr(Domain::ItemAttrMask::Duration)) {
    ctx.out.lossy_duration_count++;
  }

  if (MapParityRules::hasLossyGenericAttrs(item, rules) ||
      MapParityRules::hasLossyOpaqueAttrs(item, rules)) {
    ctx.out.lossy_custom_attr_count++;
  }

  if (ctx.out.id_space_changed && !ctx.ambiguous_client_ids.empty()) {
    uint32_t candidate_cid = 0u;
    if (ctx.current_profile.server_family == Domain::ServerFamily::Canary) {
      candidate_cid = item.getServerId();
    } else if (type != nullptr) {
      candidate_cid = type->client_id;
    }
    if (candidate_cid > 0u && ctx.ambiguous_client_ids.contains(candidate_cid)) {
      ctx.out.ambiguous_client_to_server_count++;
    }
  }

  if (item.isContainer()) {
    for (const auto &child : item.getContainerItems()) {
      if (child) {
        inspectItemForFormatChange(*child, ctx,
                                   static_cast<uint16_t>(depth + 1u));
      }
    }
  }
}

[[nodiscard]] std::unordered_set<uint32_t>
collectAmbiguousClientIds(const Domain::ItemDefinitionStore *catalog) {
  std::unordered_set<uint32_t> ambiguous;
  if (!catalog) {
    return ambiguous;
  }
  std::unordered_map<uint32_t, uint32_t> counts;
  counts.reserve(catalog->getItemTypes().size());
  for (const auto &type : catalog->getItemTypes()) {
    if (type.client_id > 0u) {
      if (++counts[type.client_id] == 2u) {
        ambiguous.insert(type.client_id);
      }
    }
  }
  return ambiguous;
}

void appendAutoAdaptedImpacts(
    const Domain::MapFormatProfile &current_profile,
    const Domain::MapFormatProfile &proposed_profile,
    const Domain::EffectiveFormatRules &next_rules, uint32_t cur_major,
    uint32_t cur_minor, uint32_t eff_next_major, uint32_t eff_next_minor,
    bool split_to_unified, FormatChangeAnalysis &out) {
  if (out.otbm_version_changed) {
    out.auto_adapted.push_back(FormatChangeImpact{
        .category = FormatChangeImpactCategory::AutoAdapted,
        .code = "otbm_version",
        .message = std::format("OTBM container version changes from v{} to v{}.",
                               Domain::toDisplayOtbmVersion(
                                   current_profile.otbm_version),
                               Domain::toDisplayOtbmVersion(
                                   proposed_profile.otbm_version)),
        .affected_count = 1u,
    });
  }

  if (proposed_profile.compress_gzip &&
      next_rules.supports_gzip_warning_on_tfs) {
    out.lossy_on_save.push_back(FormatChangeImpact{
        .category = FormatChangeImpactCategory::LossyOnSave,
        .code = "gzip_unsupported_tfs",
        .message = std::format(
            "GZIP compression is enabled for {} family, which cannot load GZIP OTBM files.",
            Domain::serverFamilyDisplayName(proposed_profile.server_family)),
        .affected_count = 1u,
    });
  } else if (out.gzip_changed) {
    out.auto_adapted.push_back(FormatChangeImpact{
        .category = FormatChangeImpactCategory::AutoAdapted,
        .code = "gzip_toggle",
        .message = proposed_profile.compress_gzip
                       ? "Map will be saved with GZIP compression enabled."
                       : "Map will be saved uncompressed (plain OTBM).",
        .affected_count = 1u,
    });
  }

  const bool cur_items_invalid_for_next =
      !next_rules.validateHeaderItems(cur_major, cur_minor,
                                      next_rules.default_otbm_version);
  const bool next_items_valid = next_rules.validateHeaderItems(
      eff_next_major, eff_next_minor, next_rules.default_otbm_version);
  if ((cur_items_invalid_for_next && next_items_valid) ||
      (cur_major == 0u && cur_minor == 0u && eff_next_major > 0u)) {
    out.header_items_upgraded = true;
    out.auto_adapted.push_back(FormatChangeImpact{
        .category = FormatChangeImpactCategory::AutoAdapted,
        .code = "header_items_upgrade",
        .message = std::format("Header items version upgrades from {}.{} to {}.{}.",
                               cur_major, cur_minor, eff_next_major,
                               eff_next_minor),
        .affected_count = 1u,
    });
  }

  if (out.fluid_mapping_changed) {
    out.auto_adapted.push_back(FormatChangeImpact{
        .category = FormatChangeImpactCategory::AutoAdapted,
        .code = "fluid_mapping",
        .message = std::format(
            "Fluid mapping changes from {} to {} ({} item(s) eligible for optional subtype remapping).",
            fluidMappingName(current_profile.fluid_mapping),
            fluidMappingName(proposed_profile.fluid_mapping),
            out.fluid_item_count),
        .affected_count = out.fluid_item_count,
    });
  }

  if (out.spawn_mode_changed && !split_to_unified) {
    out.auto_adapted.push_back(FormatChangeImpact{
        .category = FormatChangeImpactCategory::AutoAdapted,
        .code = "spawn_mode_split",
        .message = "Spawns will be written as split -monster.xml and -npc.xml sidecars.",
        .affected_count = 1u,
    });
  }
}

void appendLossyAndBlockerImpacts(
    const Domain::ChunkedMap &map,
    const Domain::MapFormatProfile &current_profile,
    const Domain::MapFormatProfile &proposed_profile,
    const Domain::EffectiveFormatRules &next_rules,
    const Domain::MapFormatProfile *workspace_intent, bool split_to_unified,
    FormatChangeAnalysis &out) {
  auto pushLossy = [&](std::string code, std::string msg, size_t count) {
    out.lossy_on_save.push_back(FormatChangeImpact{
        .category = FormatChangeImpactCategory::LossyOnSave,
        .code = std::move(code),
        .message = std::move(msg),
        .affected_count = count,
    });
  };

  if (out.lossy_server_id_overflow_count > 0u) {
    pushLossy("lossy_server_id_overflow",
              std::format("{} item(s) have serverId > 65535 and cannot be preserved without AttributeMap (128).",
                          out.lossy_server_id_overflow_count),
              out.lossy_server_id_overflow_count);
  }
  if (out.lossy_desc_count > 0u) {
    pushLossy("lossy_desc",
              std::format("{} item(s) carry custom descriptions omitted/ignored without AttributeMap (128).",
                          out.lossy_desc_count),
              out.lossy_desc_count);
  }
  if (out.lossy_podium_count > 0u) {
    pushLossy("lossy_podium",
              std::format("{} podium item(s) have outfit/LookTypeEx data omitted under target format.",
                          out.lossy_podium_count),
              out.lossy_podium_count);
  }
  if (out.lossy_tier_count > 0u) {
    pushLossy("lossy_tier",
              std::format("{} item(s) carry classification tier values omitted under target format.",
                          out.lossy_tier_count),
              out.lossy_tier_count);
  }
  if (out.lossy_duration_count > 0u) {
    pushLossy("lossy_duration",
              std::format("{} item(s) carry Duration attributes omitted under target format.",
                          out.lossy_duration_count),
              out.lossy_duration_count);
  }
  if (out.lossy_custom_attr_count > 0u) {
    pushLossy("lossy_custom_attrs",
              std::format("{} item(s) carry custom/opaque attributes omitted under target format.",
                          out.lossy_custom_attr_count),
              out.lossy_custom_attr_count);
  }

  if (const auto *tfs_zones = map.getTfsZoneStore();
      tfs_zones && !tfs_zones->empty()) {
    if (proposed_profile.zone_system_id != Domain::ZoneSystems::kTfs ||
        !next_rules.allow_tfs_zone_flag_0x0040) {
      out.lossy_tfs_zone_tile_count = tfs_zones->spatialIndex().tileCount();
      pushLossy("lossy_tfs_zones",
                std::format("{} TFS zone tile(s) (flag 0x0040) will be omitted under proposed zone settings.",
                            out.lossy_tfs_zone_tile_count),
                out.lossy_tfs_zone_tile_count);
    }
  }
  if (const auto *canary_zones = map.getCanaryZoneStore();
      canary_zones && !canary_zones->empty()) {
    if (proposed_profile.zone_system_id != Domain::ZoneSystems::kCanary ||
        !next_rules.allow_canary_tile_zone_19) {
      out.lossy_canary_zone_tile_count =
          canary_zones->spatialIndex().tileCount();
      pushLossy("lossy_canary_zones",
                std::format("{} Canary zone tile(s) (and {} named zone(s)) will be omitted under proposed zone settings.",
                            out.lossy_canary_zone_tile_count,
                            canary_zones->getZones().size()),
                out.lossy_canary_zone_tile_count);
    }
  }

  if (split_to_unified) {
    pushLossy("spawn_mode_unified",
              out.lossy_split_spawn_creature_count > 0u
                  ? std::format("Switching Split -> Unified spawns will omit weights/alternatives/separate NPC radius on {} entry(ies).",
                                out.lossy_split_spawn_creature_count)
                  : std::string("Switching Split -> Unified spawns changes sidecars to single -spawn.xml (no weights/alternatives)."),
              out.lossy_split_spawn_creature_count);
  }

  if (out.id_space_changed) {
    std::string msg = std::format(
        "Switching item ID space ({} -> {}) requires Save Converted Copy.",
        Domain::serverFamilyDisplayName(current_profile.server_family),
        Domain::serverFamilyDisplayName(proposed_profile.server_family));
    if (out.ambiguous_client_to_server_count > 0u) {
      msg += std::format(
          " Estimated {} placed item(s) have ambiguous ClientId -> ServerId mappings.",
          out.ambiguous_client_to_server_count);
    } else if (out.catalog_ambiguous_client_id_count > 0u) {
      msg += std::format(
          " Loaded catalog contains {} ambiguous ClientId -> ServerId group(s).",
          out.catalog_ambiguous_client_id_count);
    }
    out.requires_converted_copy.push_back(FormatChangeImpact{
        .category = FormatChangeImpactCategory::RequiresConvertedCopy,
        .code = "id_space_change",
        .message = std::move(msg),
        .affected_count = out.ambiguous_client_to_server_count > 0u
                              ? out.ambiguous_client_to_server_count
                              : out.catalog_ambiguous_client_id_count,
    });
  }

  if (workspace_intent != nullptr &&
      !proposed_profile.isSecondMapCompatibleWith(*workspace_intent)) {
    out.workspace_tab_conflict = true;
    out.requires_converted_copy.push_back(FormatChangeImpact{
        .category = FormatChangeImpactCategory::RequiresConvertedCopy,
        .code = "workspace_conflict",
        .message = "Proposed spawn mode or zone system conflicts with other open tabs in this workspace.",
        .affected_count = 1u,
    });
  }
}

} // namespace

FormatChangeAnalysis MapFormatChangeAnalyzer::analyze(
    const Domain::ChunkedMap &map, const Domain::ItemDefinitionStore *catalog,
    const Domain::MapFormatProfile &current_profile,
    const Domain::MapFormatProfile &proposed_profile,
    const Domain::ClientVersion *client_version,
    const Domain::MapFormatProfile *workspace_intent,
    uint32_t proposed_items_major, uint32_t proposed_items_minor) {
  FormatChangeAnalysis out;

  const auto &cur_ver = map.getVersion();
  const uint32_t cur_major = cur_ver.items_major_version;
  const uint32_t cur_minor = cur_ver.items_minor_version;

  const Domain::ClientVersion *effective_client =
      (client_version &&
       Domain::inferServerFamily(client_version->getDataSource()) ==
           proposed_profile.server_family)
          ? client_version
          : nullptr;
  const bool same_family =
      current_profile.server_family == proposed_profile.server_family;
  const uint32_t req_major =
      proposed_items_major > 0u ? proposed_items_major
                                : (same_family ? cur_major : 0u);
  const uint32_t req_minor =
      (proposed_items_major > 0u || proposed_items_minor > 0u)
          ? proposed_items_minor
          : (same_family ? cur_minor : 0u);

  const Domain::EffectiveFormatRules next_rules = Domain::resolveFormatRules(
      proposed_profile, effective_client, req_major, req_minor);

  const uint32_t eff_next_major =
      req_major > 0u ? req_major : next_rules.default_items_major;
  const uint32_t eff_next_minor =
      (req_major > 0u || req_minor > 0u) ? req_minor
                                         : next_rules.default_items_minor;

  out.otbm_version_changed =
      current_profile.otbm_version != proposed_profile.otbm_version;
  out.gzip_changed =
      current_profile.compress_gzip != proposed_profile.compress_gzip;
  out.fluid_mapping_changed =
      current_profile.fluid_mapping != proposed_profile.fluid_mapping;
  out.spawn_mode_changed =
      current_profile.spawn_mode != proposed_profile.spawn_mode;
  out.id_space_changed =
      current_profile.server_family != proposed_profile.server_family;

  const std::unordered_set<uint32_t> ambiguous_cids =
      out.id_space_changed ? collectAmbiguousClientIds(catalog)
                           : std::unordered_set<uint32_t>{};
  out.catalog_ambiguous_client_id_count = ambiguous_cids.size();

  const bool split_to_unified =
      current_profile.usesSplitSpawns() && !proposed_profile.usesSplitSpawns();

  // Single pass across map tiles for exact item & spawn counts
  ItemScanContext scan_ctx{
      .catalog = catalog,
      .catalog_available = catalog != nullptr && !catalog->getItemTypes().empty(),
      .current_profile = current_profile,
      .proposed_profile = proposed_profile,
      .next_rules = next_rules,
      .ambiguous_client_ids = ambiguous_cids,
      .out = out,
  };
  map.forEachTile([&](const Domain::Tile *tile) {
    if (!tile) {
      return;
    }
    if (const Domain::Item *ground = tile->getGround()) {
      inspectItemForFormatChange(*ground, scan_ctx);
    }
    for (const auto &item : tile->getItems()) {
      if (item) {
        inspectItemForFormatChange(*item, scan_ctx);
      }
    }
    if (split_to_unified) {
      if (const Domain::Creature *c = tile->getCreature()) {
        if (!c->alternatives.empty() || c->weight.has_value()) {
          out.lossy_split_spawn_creature_count++;
        }
      }
      if (const Domain::Spawn *s = tile->getSpawn()) {
        if (s->npc_radius > 0 && s->npc_radius != s->radius) {
          out.lossy_split_spawn_creature_count++;
        }
      }
    }
  });

  appendAutoAdaptedImpacts(current_profile, proposed_profile, next_rules,
                           cur_major, cur_minor, eff_next_major, eff_next_minor,
                           split_to_unified, out);
  appendLossyAndBlockerImpacts(map, current_profile, proposed_profile,
                               next_rules, workspace_intent, split_to_unified,
                               out);

  return out;
}

FormatChangeAnalysis MapFormatChangeAnalyzer::analyze(
    const Domain::ChunkedMap &map, const ClientDataService *client_data,
    const Domain::MapFormatProfile &current_profile,
    const Domain::MapFormatProfile &proposed_profile,
    const Domain::ClientVersion *client_version,
    const Domain::MapFormatProfile *workspace_intent,
    uint32_t proposed_items_major, uint32_t proposed_items_minor) {
  const Domain::ItemDefinitionStore *catalog =
      client_data ? &client_data->getItemDefinitionStore() : nullptr;
  return analyze(map, catalog, current_profile, proposed_profile,
                 client_version, workspace_intent, proposed_items_major,
                 proposed_items_minor);
}

} // namespace MapEditor::Services
