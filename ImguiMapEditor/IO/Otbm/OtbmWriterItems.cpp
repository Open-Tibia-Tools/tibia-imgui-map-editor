#include "OtbmWriterInternal.h"
#include "Domain/FluidColorMap.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "IO/Otbm/OtbmAttributeMapCodec.h"
#include "IO/Otbm/OtbmItemAttrCodec.h"
#include <algorithm>
#include <cstdint>
#include <spdlog/spdlog.h>
#include <string>
#include <vector>

namespace MapEditor::IO::OtbmWriterDetail {
namespace {

using Domain::EffectiveFormatRules;
using Domain::Item;
using Domain::ItemAttrMask;
using Domain::PodiumWireEncoding;

[[nodiscard]] bool isRuntimeStateAttr(uint8_t attr_id) noexcept {
  return attr_id >= static_cast<uint8_t>(OtbmAttribute::DecayingState) &&
         attr_id <= static_cast<uint8_t>(OtbmAttribute::SleepStart);
}

void writeNativeStringAttr(NodeFileWriteHandle &writer, OtbmAttribute attr,
                           const std::string &value, uint32_t item_id,
                           const char *label, ConversionContext &ctx) {
  if (value.empty()) {
    return;
  }
  const OtbmStringCheck check =
      OtbmItemAttrCodec::inspectOtbmString(value, ctx.rules);
  OtbmItemAttrCodec::recordItemStringDiagnostics(check, item_id, label,
                                                 value.size(), ctx);
  if (check.exceeds_wire_u16) {
    return;
  }
  writer.writeU8(static_cast<uint8_t>(attr));
  writer.writeString(value);
}

void writeNativeChargesAttr(NodeFileWriteHandle &writer, const Item &item,
                            OtbmVersion version, bool is_stackable,
                            bool is_splash, bool is_fluid,
                            ConversionContext &ctx) {
  const EffectiveFormatRules &rules = ctx.rules;
  const bool allow_u16_charges =
      rules.supports_charges_u16 && rules.allowsItemAttr(ItemAttrMask::Charges);
  const bool allow_u8_rune_charges =
      rules.allowsItemAttr(ItemAttrMask::RuneCharges);
  const bool allow_count = rules.allowsItemAttr(ItemAttrMask::Count);

  if (const auto chg = OtbmItemAttrCodec::resolvePreservedInt32(
          item, "charges", item.getCharges(), 0xFFFF)) {
    if (*chg > 0 && *chg <= 0xFFFF) {
      if (allow_u16_charges) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Charges));
        writer.writeU16(static_cast<uint16_t>(*chg));
      } else if (*chg <= 0xFF && allow_u8_rune_charges) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::RuneCharges));
        writer.writeU8(static_cast<uint8_t>(*chg));
      } else {
        ctx.omitted_legacy_charges++;
        ctx.diagnostics.omitted_incompatible_item_attrs++;
      }
    }
    return;
  }

  // Preserve RuneCharges / Count loaded on non-stackable items where charges_ stayed 0.
  const uint16_t subtype = item.getCount();
  if (is_stackable || is_splash || is_fluid || subtype == 1u) {
    return;
  }

  const auto *item_type = item.getType();
  const bool is_client_charges =
      item_type &&
      Domain::hasFlag(item_type->flags, Domain::ItemFlag::ClientCharges);
  if (allow_u16_charges && is_client_charges) {
    writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Charges));
    writer.writeU16(subtype);
  } else if (version == OtbmVersion::V1) {
    if (subtype > 0u && subtype <= 0xFFu && allow_u8_rune_charges) {
      writer.writeU8(static_cast<uint8_t>(OtbmAttribute::RuneCharges));
      writer.writeU8(static_cast<uint8_t>(subtype));
    } else if (subtype > 0u && allow_u16_charges) {
      writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Charges));
      writer.writeU16(subtype);
    } else if (subtype > 0u) {
      ctx.omitted_legacy_charges++;
      ctx.diagnostics.omitted_incompatible_item_attrs++;
    }
  } else if (subtype <= 0xFFu && allow_count) {
    writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Count));
    writer.writeU8(static_cast<uint8_t>(subtype));
  } else if (allow_u16_charges) {
    writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Charges));
    writer.writeU16(subtype);
  } else {
    ctx.omitted_legacy_charges++;
    ctx.diagnostics.omitted_incompatible_item_attrs++;
  }
}

void writeSpecificItemAttrs(NodeFileWriteHandle &writer, const Item &item,
                            ConversionContext &ctx) {
  const EffectiveFormatRules &rules = ctx.rules;

  if (const Domain::Position *dest = item.getTeleportDestination()) {
    if (!rules.allowsItemAttr(ItemAttrMask::TeleportDest)) {
      ctx.diagnostics.omitted_incompatible_item_attrs++;
    } else if (isValidOtbmPosition(*dest)) {
      writer.writeU8(static_cast<uint8_t>(OtbmAttribute::TeleportDest));
      writer.writeU16(static_cast<uint16_t>(dest->x));
      writer.writeU16(static_cast<uint16_t>(dest->y));
      writer.writeU8(static_cast<uint8_t>(dest->z));
    } else if (++ctx.skipped_out_of_range_teleports == 1) {
      spdlog::warn("OTBM item {} teleport dest ({},{},{}) out of range, omitting",
                   item.getServerId(), dest->x, dest->y, dest->z);
    }
  }

  if (const uint32_t door_id = item.getDoorId(); door_id > 0) {
    if (!rules.allowsItemAttr(ItemAttrMask::HouseDoorId)) {
      ctx.diagnostics.omitted_incompatible_item_attrs++;
    } else if (door_id > 0xFFu) {
      if (++ctx.door_id_overflows == 1) {
        spdlog::warn("OTBM item {} door ID {} exceeds 255, omitting",
                     item.getServerId(), door_id);
      }
    } else {
      writer.writeU8(static_cast<uint8_t>(OtbmAttribute::HouseDoorId));
      writer.writeU8(static_cast<uint8_t>(door_id));
    }
  }

  if (const uint32_t depot_id = item.getDepotId(); depot_id > 0) {
    if (!rules.allowsItemAttr(ItemAttrMask::DepotId)) {
      ctx.diagnostics.omitted_incompatible_item_attrs++;
    } else if (depot_id > 0xFFFFu) {
      if (++ctx.depot_id_overflows == 1) {
        spdlog::warn("OTBM item {} depot ID {} exceeds 65535, omitting",
                     item.getServerId(), depot_id);
      }
    } else {
      if (depot_id > 0xFFu && ++ctx.depot_id_gt_255 == 1) {
        spdlog::warn(
            "OTBM item {} depot ID {} exceeds 255 (may fail in older servers/Redux)",
            item.getServerId(), depot_id);
      }
      writer.writeU8(static_cast<uint8_t>(OtbmAttribute::DepotId));
      writer.writeU16(static_cast<uint16_t>(depot_id));
    }
  }

  if (const uint32_t duration = item.getDuration(); duration > 0) {
    if (rules.allowsItemAttr(ItemAttrMask::Duration)) {
      writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Duration));
      writer.writeU32(duration);
    } else {
      ctx.diagnostics.omitted_incompatible_item_attrs++;
    }
  }

  if (item.hasPodiumOutfit()) {
    if (rules.podium_encoding == PodiumWireEncoding::OtbmAttr40 &&
        rules.allowsItemAttr(ItemAttrMask::PodiumOutfit)) {
      OtbmItemAttrCodec::writePodiumOutfitAttr40(writer, item);
    } else if (rules.podium_encoding ==
                   PodiumWireEncoding::CanaryAttributeMap128 &&
               rules.allowsItemAttr(ItemAttrMask::AttributeMap)) {
      // Projected into AttributeMap (128).
    } else {
      ctx.diagnostics.omitted_incompatible_item_attrs++;
    }
  }
}

void writeItemAttributes(NodeFileWriteHandle &writer, const Item &item,
                         uint32_t effective_server_id, OtbmVersion version,
                         ConversionContext &ctx) {
  const EffectiveFormatRules &rules = ctx.rules;
  const auto *item_type = item.getType();
  if (!item_type && ctx.client_data) {
    item_type = (ctx.mode == OtbmConversionMode::ToServer)
                    ? ctx.client_data->getItemTypeByClientId(item.getServerId())
                    : ctx.client_data->getItemTypeByServerId(item.getServerId());
  }
  uint16_t subtype = item.getCount();
  const bool is_stackable = item_type && item_type->isStackable();
  const bool is_splash = item_type && item_type->isSplash();
  const bool is_fluid = item_type && item_type->isFluidContainer();
  if ((is_splash || is_fluid) && ctx.fluid_remap.has_value() &&
      ctx.fluid_remap->from != ctx.fluid_remap->to &&
      subtype != Domain::LIQUID_NONE) {
    subtype = Domain::translateFluidId(subtype, ctx.fluid_remap->from,
                                       ctx.fluid_remap->to);
  }

  auto clampWireU8Subtype = [&](uint16_t raw_subtype) -> uint8_t {
    if (raw_subtype > 0xFFu) {
      if (++ctx.clamped_u8_subtypes == 1) {
        spdlog::warn("OTBM item {} subtype {} exceeds 255; clamping to 255",
                     item.getServerId(), raw_subtype);
      }
      return 0xFFu;
    }
    return static_cast<uint8_t>(raw_subtype);
  };

  if (version == OtbmVersion::V1 && (is_stackable || is_splash || is_fluid)) {
    if (!rules.supports_v1_inline_count) {
      ctx.diagnostics.warnings_v1_inline_count++;
    }
    writer.writeU8(clampWireU8Subtype(subtype));
  }
  if (version >= OtbmVersion::V2 && (is_stackable || is_splash || is_fluid)) {
    if (rules.allowsItemAttr(ItemAttrMask::Count)) {
      writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Count));
      writer.writeU8(clampWireU8Subtype(subtype));
    } else {
      ctx.diagnostics.omitted_incompatible_item_attrs++;
    }
  }

  if (rules.allowsItemAttr(ItemAttrMask::AttributeMap)) {
    OtbmAttributeMapCodec::writeAttributeMapIfNonEmpty(writer, item,
                                                       effective_server_id, ctx);
  } else {
    OtbmAttributeMapCodec::countOmittedGenericAttrs(item, ctx);
  }

  writeNativeChargesAttr(writer, item, version, is_stackable, is_splash,
                         is_fluid, ctx);

  if (const auto aid = OtbmItemAttrCodec::resolvePreservedInt32(
          item, "aid", item.getActionId(), 0xFFFF);
      aid && *aid > 0 && *aid <= 0xFFFF) {
    if (rules.allowsItemAttr(ItemAttrMask::ActionId)) {
      writer.writeU8(static_cast<uint8_t>(OtbmAttribute::ActionId));
      writer.writeU16(static_cast<uint16_t>(*aid));
    } else {
      ctx.diagnostics.omitted_incompatible_item_attrs++;
    }
  }
  if (const auto uid = OtbmItemAttrCodec::resolvePreservedInt32(
          item, "uid", item.getUniqueId(), 0xFFFF);
      uid && *uid > 0 && *uid <= 0xFFFF) {
    if (rules.allowsItemAttr(ItemAttrMask::UniqueId)) {
      writer.writeU8(static_cast<uint8_t>(OtbmAttribute::UniqueId));
      writer.writeU16(static_cast<uint16_t>(*uid));
    } else {
      ctx.diagnostics.omitted_incompatible_item_attrs++;
    }
  }

  if (!item.getText().empty()) {
    if (rules.allowsItemAttr(ItemAttrMask::Text)) {
      writeNativeStringAttr(writer, OtbmAttribute::Text, item.getText(),
                            item.getServerId(), "text", ctx);
    } else {
      ctx.diagnostics.omitted_incompatible_item_attrs++;
    }
  }

  if (!item.getDescription().empty()) {
    if (rules.encode_desc_in_attribute_map &&
        rules.allowsItemAttr(ItemAttrMask::AttributeMap)) {
      // Encoded as "desc" inside AttributeMap (128).
    } else if (rules.allowsItemAttr(ItemAttrMask::Desc)) {
      writeNativeStringAttr(writer, OtbmAttribute::Desc, item.getDescription(),
                            item.getServerId(), "description", ctx);
    } else {
      ctx.diagnostics.omitted_incompatible_item_attrs++;
    }
  }

  if (const auto tier = OtbmItemAttrCodec::resolvePreservedInt32(
          item, "tier", item.getTier(), 0xFF);
      tier && *tier > 0) {
    if (rules.encode_tier_in_attribute_map &&
        rules.allowsItemAttr(ItemAttrMask::AttributeMap)) {
      // Encoded as "tier" inside AttributeMap (128).
    } else if (*tier <= 0xFF && rules.allowsItemAttr(ItemAttrMask::Tier)) {
      writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Tier));
      writer.writeU8(static_cast<uint8_t>(*tier));
    } else {
      ctx.diagnostics.omitted_incompatible_item_attrs++;
    }
  }

  writeSpecificItemAttrs(writer, item, ctx);

  auto &emitted_custom_opaque_ids = ctx.emitted_custom_opaque_ids_scratch;
  emitted_custom_opaque_ids.clear();
  if (!rules.custom_native_attrs.empty()) {
    OtbmItemAttrCodec::writeCustomNativeAttrs(writer, item, ctx,
                                              emitted_custom_opaque_ids);
  }

  if (item.hasOpaqueAttributes()) {
    for (const auto &oa : item.getOpaqueAttributes()) {
      if (!emitted_custom_opaque_ids.empty() &&
          std::find(emitted_custom_opaque_ids.begin(),
                    emitted_custom_opaque_ids.end(),
                    oa.attributeId) != emitted_custom_opaque_ids.end()) {
        continue;
      }
      const bool allowed =
          isRuntimeStateAttr(oa.attributeId)
              ? rules.allowsItemAttr(ItemAttrMask::RuntimeState17_21)
              : rules.allowsItemAttr(ItemAttrMask::OpaqueUnknown);
      if (!allowed) {
        ctx.diagnostics.omitted_incompatible_item_attrs++;
        continue;
      }
      writer.writeU8(oa.attributeId);
      if (!oa.rawBytes.empty()) {
        writer.writeRAW(oa.rawBytes.data(), oa.rawBytes.size());
      }
    }
  }
}

} // namespace

bool writeItem(NodeFileWriteHandle &writer, const Item *item,
               OtbmVersion version, ConversionContext &ctx, int depth) {
  if (!item) {
    return false;
  }

  if (depth >= kMaxContainerDepth) {
    if (++ctx.container_depth_exceeded == 1) {
      spdlog::warn("OTBM container depth exceeded max ({}), stopping recursion",
                   kMaxContainerDepth);
    }
    return false;
  }

  if (const auto *invalid = item->getInvalidOtbmData()) {
    if (invalid->hasRawNode()) {
      writePreservedNode(writer, *invalid->rawNode, depth, ctx);
      return true;
    }
    if (invalid->hasRawInlineBytes()) {
      return true; // Serialized by parent tile (inline or converted child node).
    }
  }

  const uint32_t id_to_write = convertItemId(item->getServerId(), ctx);
  if (id_to_write > 0xFFFFu &&
      !ctx.rules.allowsItemAttr(ItemAttrMask::AttributeMap)) {
    ctx.diagnostics.omitted_incompatible_item_attrs++;
    if (++ctx.non_attrmap_ext_ids == 1) {
      spdlog::warn(
          "OTBM item ID {} exceeds 65535 on target without AttributeMap (128) support (writing 0)",
          id_to_write);
    }
  }

  writer.startNode(static_cast<uint8_t>(OtbmNode::Item));
  writer.writeU16(id_to_write > 0xFFFFu ? 0u
                                        : static_cast<uint16_t>(id_to_write));

  writeItemAttributes(writer, *item, id_to_write, version, ctx);

  const auto &container_items = item->getContainerItems();
  if (!container_items.empty()) {
    if (depth + 1 >= kMaxContainerDepth) {
      if (++ctx.container_depth_exceeded == 1) {
        spdlog::warn(
            "OTBM container depth exceeded max ({}), stopping recursion",
            kMaxContainerDepth);
      }
    } else {
      for (const auto &contained : container_items) {
        writeItem(writer, contained.get(), version, ctx, depth + 1);
      }
    }
  }

  writer.endNode();
  return true;
}

} // namespace MapEditor::IO::OtbmWriterDetail
