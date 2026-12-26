#include "OtbmWriterInternal.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include <climits>
#include <cstdint>
#include <cstring>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>
#include <variant>
#include <vector>

namespace MapEditor::IO::OtbmWriterDetail {
namespace {

// Standard OTBM AttributeMap (128) wire types (RME Redux / TFS / Canary)
enum class WireAttrType : uint8_t { String = 1, Integer = 2, Float = 3, Boolean = 4, Double = 5 };

struct AttrMapEntry {
    std::string key;
    std::string str_value;
    uint32_t int_value = 0;
    double double_value = 0.0;
    WireAttrType type = WireAttrType::Integer;
};

template <typename NarrowT>
std::optional<int32_t> resolvePreservedInt32(
    const Domain::Item& item, const char* key, NarrowT typed_val, int64_t max_native) {
    if (const auto* attr = item.getGenericAttribute(key)) {
        if (const auto* v = std::get_if<int64_t>(attr)) {
            const bool overflows_native = (*v < 0 || *v > max_native);
            if (overflows_native && static_cast<NarrowT>(*v) == typed_val &&
                *v >= INT32_MIN && *v <= INT32_MAX) {
                return static_cast<int32_t>(*v);
            }
        }
    }
    return typed_val > 0 ? std::optional<int32_t>(static_cast<int32_t>(typed_val)) : std::nullopt;
}

std::vector<AttrMapEntry> buildAttributeMapEntries(
    const Domain::Item& item, uint32_t effective_server_id, ConversionContext& ctx) {
    std::vector<AttrMapEntry> entries;
    auto pushInt = [&entries](const char* key, int32_t v) {
        entries.push_back({key, {}, static_cast<uint32_t>(v), 0.0, WireAttrType::Integer});
    };

    if (effective_server_id > 0xFFFF) {
        entries.push_back({"serverId", {}, effective_server_id, 0.0, WireAttrType::Integer});
    }
    if (const auto aid = resolvePreservedInt32(item, "aid", item.getActionId(), 0xFFFF)) pushInt("aid", *aid);
    if (const auto uid = resolvePreservedInt32(item, "uid", item.getUniqueId(), 0xFFFF)) pushInt("uid", *uid);
    if (!item.getText().empty()) entries.push_back({"text", item.getText(), 0, 0.0, WireAttrType::String});
    if (!item.getDescription().empty()) entries.push_back({"desc", item.getDescription(), 0, 0.0, WireAttrType::String});
    if (const auto tier = resolvePreservedInt32(item, "tier", item.getTier(), 0xFF)) pushInt("tier", *tier);
    if (const auto chg = resolvePreservedInt32(item, "charges", item.getCharges(), 0xFFFF)) pushInt("charges", *chg);

    for (const auto& [key, val] : item.getGenericAttributes()) {
        if (key.size() > 0xFFFF) {
            if (++ctx.invalid_generic_attrs == 1) {
                spdlog::warn("Generic attribute key exceeds 65535 bytes ({}), skipping", key.size());
            }
            continue;
        }
        // Strip stale serverId when effective_server_id <= 0xFFFF; typed keys already emitted above.
        if (key == "serverId" || key == "aid" || key == "uid" ||
            key == "text" || key == "desc" || key == "tier" || key == "charges") {
            continue;
        }

        if (const auto* s = std::get_if<std::string>(&val)) {
            entries.push_back({key, *s, 0, 0.0, WireAttrType::String});
        } else if (const auto* iv = std::get_if<int64_t>(&val)) {
            if (*iv < INT32_MIN || *iv > INT32_MAX) {
                if (++ctx.invalid_generic_attrs == 1) {
                    spdlog::warn("Generic attribute '{}' value {} out of INT32 range, skipping", key, *iv);
                }
                continue;
            }
            entries.push_back({key, {}, static_cast<uint32_t>(static_cast<int32_t>(*iv)), 0.0, WireAttrType::Integer});
        } else if (const auto* fv = std::get_if<float>(&val)) {
            uint32_t raw = 0;
            std::memcpy(&raw, fv, sizeof(raw));
            entries.push_back({key, {}, raw, 0.0, WireAttrType::Float});
        } else if (const auto* bv = std::get_if<bool>(&val)) {
            entries.push_back({key, {}, *bv ? 1U : 0U, 0.0, WireAttrType::Boolean});
        } else if (const auto* dv = std::get_if<double>(&val)) {
            entries.push_back({key, {}, 0, *dv, WireAttrType::Double});
        }
    }

    if (entries.size() > 0xFFFF) {
        if (++ctx.truncated_attr_maps == 1) {
            spdlog::warn("OTBM item {} AttributeMap has {} entries; truncating to 65535",
                         item.getServerId(), entries.size());
        }
        entries.resize(0xFFFF);
    }
    return entries;
}

void writeAttributeMapIfNonEmpty(
    NodeFileWriteHandle& writer, const Domain::Item& item,
    uint32_t effective_server_id, ConversionContext& ctx) {
    const auto entries = buildAttributeMapEntries(item, effective_server_id, ctx);
    if (entries.empty()) return;

    writer.writeU8(static_cast<uint8_t>(OtbmAttribute::AttributeMap));
    writer.writeU16(static_cast<uint16_t>(entries.size()));
    for (const auto& entry : entries) {
        writer.writeString(entry.key);
        writer.writeU8(static_cast<uint8_t>(entry.type));
        switch (entry.type) {
            case WireAttrType::String:
                writer.writeLongString(entry.str_value);
                break;
            case WireAttrType::Boolean:
                writer.writeU8(static_cast<uint8_t>(entry.int_value));
                break;
            case WireAttrType::Double: {
                uint64_t raw = 0;
                std::memcpy(&raw, &entry.double_value, sizeof(raw));
                writer.writeU64(raw);
                break;
            }
            case WireAttrType::Integer:
            case WireAttrType::Float:
            default:
                writer.writeU32(entry.int_value);
                break;
        }
    }
}

void writePodiumOutfit(NodeFileWriteHandle& writer, const Domain::Item& item) {
    const Domain::PodiumData* podium = item.getPodiumData();
    if (!podium) return;

    const uint8_t flags = static_cast<uint8_t>(
        (podium->show_platform ? (1u << 0) : 0u) |
        (podium->show_outfit ? (1u << 1) : 0u) |
        (podium->show_mount ? (1u << 2) : 0u));

    writer.writeU8(static_cast<uint8_t>(OtbmAttribute::PodiumOutfit));
    writer.writeU8(flags);
    writer.writeU8(podium->direction);
    writer.writeU16(podium->look_type);
    writer.writeU8(podium->look_head);
    writer.writeU8(podium->look_body);
    writer.writeU8(podium->look_legs);
    writer.writeU8(podium->look_feet);
    writer.writeU8(podium->look_addon);
    writer.writeU16(podium->look_mount);
    writer.writeU8(podium->mount_head);
    writer.writeU8(podium->mount_body);
    writer.writeU8(podium->mount_legs);
    writer.writeU8(podium->mount_feet);
}

void writeNativeStringAttr(
    NodeFileWriteHandle& writer, OtbmAttribute attr, const std::string& value,
    uint32_t item_id, const char* label, ConversionContext& ctx) {
    if (value.empty()) return;
    if (value.size() > 0xFFFF) {
        if (++ctx.oversized_item_strings == 1) {
            spdlog::warn("OTBM item {} {} exceeds 65535 bytes ({}), omitting native attribute",
                         item_id, label, value.size());
        }
        return;
    }
    writer.writeU8(static_cast<uint8_t>(attr));
    writer.writeString(value);
}

void writeNativeChargesAttr(
    NodeFileWriteHandle& writer, const Domain::Item& item, OtbmVersion version,
    uint32_t items_minor_version, uint32_t client_version,
    bool is_stackable, bool is_splash, bool is_fluid, ConversionContext& ctx) {
    const bool supports_charges = (version == OtbmVersion::V5 ||
                                   items_minor_version >= kOtbMinorWithCharges ||
                                   client_version >= kClientVersionWithCharges);
    if (const auto chg = resolvePreservedInt32(item, "charges", item.getCharges(), 0xFFFF)) {
        if (*chg > 0 && *chg <= 0xFFFF) {
            if (supports_charges) {
                writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Charges));
                writer.writeU16(static_cast<uint16_t>(*chg));
            } else if (*chg <= 0xFF) {
                writer.writeU8(static_cast<uint8_t>(OtbmAttribute::RuneCharges));
                writer.writeU8(static_cast<uint8_t>(*chg));
            } else {
                ctx.omitted_legacy_charges++;
            }
        }
        return;
    }

    // Preserve RuneCharges / Count loaded on non-stackable items where charges_ stayed 0.
    const uint16_t subtype = item.getCount();
    if (is_stackable || is_splash || is_fluid || subtype == 1) return;

    const auto* item_type = item.getType();
    const bool is_client_charges = item_type &&
        Domain::hasFlag(item_type->flags, Domain::ItemFlag::ClientCharges);
    if (supports_charges && is_client_charges) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Charges));
        writer.writeU16(subtype);
    } else if (version == OtbmVersion::V1) {
        if (subtype > 0 && subtype <= 0xFF) {
            writer.writeU8(static_cast<uint8_t>(OtbmAttribute::RuneCharges));
            writer.writeU8(static_cast<uint8_t>(subtype));
        } else if (subtype > 0xFF) {
            ctx.omitted_legacy_charges++;
        }
    } else if (subtype <= 0xFF) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Count));
        writer.writeU8(static_cast<uint8_t>(subtype));
    } else if (supports_charges) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Charges));
        writer.writeU16(subtype);
    } else {
        ctx.omitted_legacy_charges++;
    }
}

void writeSpecificItemAttrs(
    NodeFileWriteHandle& writer, const Domain::Item& item,
    OtbmVersion version, ConversionContext& ctx) {
    if (const Domain::Position* dest = item.getTeleportDestination()) {
        if (isValidOtbmPosition(*dest)) {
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
        if (door_id > 0xFF) {
            if (++ctx.door_id_overflows == 1) {
                spdlog::warn("OTBM item {} door ID {} exceeds 255, omitting", item.getServerId(), door_id);
            }
        } else {
            writer.writeU8(static_cast<uint8_t>(OtbmAttribute::HouseDoorId));
            writer.writeU8(static_cast<uint8_t>(door_id));
        }
    }

    if (const uint32_t depot_id = item.getDepotId(); depot_id > 0) {
        if (depot_id > 0xFFFF) {
            if (++ctx.depot_id_overflows == 1) {
                spdlog::warn("OTBM item {} depot ID {} exceeds 65535, omitting", item.getServerId(), depot_id);
            }
        } else {
            if (depot_id > 0xFF && ++ctx.depot_id_gt_255 == 1) {
                spdlog::warn("OTBM item {} depot ID {} exceeds 255 (may fail in older servers/Redux)",
                             item.getServerId(), depot_id);
            }
            writer.writeU8(static_cast<uint8_t>(OtbmAttribute::DepotId));
            writer.writeU16(static_cast<uint16_t>(depot_id));
        }
    }

    if (const uint32_t duration = item.getDuration(); duration > 0) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Duration));
        writer.writeU32(duration);
    }

    if (version != OtbmVersion::V5 && item.hasPodiumOutfit()) {
        writePodiumOutfit(writer, item);
    }
}

} // namespace

bool writeItem(
    NodeFileWriteHandle& writer, const Domain::Item* item, OtbmVersion version,
    uint32_t items_minor_version, uint32_t client_version,
    ConversionContext& ctx, int depth) {
    if (!item) return false;

    if (depth >= kMaxContainerDepth) {
        if (++ctx.container_depth_exceeded == 1) {
            spdlog::warn("OTBM container depth exceeded max ({}), stopping recursion", kMaxContainerDepth);
        }
        return false;
    }

    if (const auto* invalid = item->getInvalidOtbmData()) {
        if (invalid->hasRawNode()) {
            writePreservedNode(writer, *invalid->rawNode, depth, ctx);
            return true;
        }
        if (invalid->hasRawInlineBytes()) {
            return true; // Serialized in parent tile's inline attribute section.
        }
    }

    const uint32_t id_to_write = convertItemId(item->getServerId(), ctx);
    if (id_to_write > 0xFFFF && version != OtbmVersion::V4 && ++ctx.non_v4_ext_ids == 1) {
        spdlog::warn("OTBM item ID {} exceeds 65535 on non-V4 target (writing 0)", id_to_write);
    }

    writer.startNode(static_cast<uint8_t>(OtbmNode::Item));
    writer.writeU16(id_to_write > 0xFFFF ? 0 : static_cast<uint16_t>(id_to_write));

    const auto* item_type = item->getType();
    const uint16_t subtype = item->getCount();
    const bool is_stackable = item_type && item_type->isStackable();
    const bool is_splash = item_type && item_type->isSplash();
    const bool is_fluid = item_type && item_type->isFluidContainer();

    // V1: inline count ONLY for known stackable/splash/fluid items (never bogus 0x01 for unknown)
    if (version == OtbmVersion::V1 && (is_stackable || is_splash || is_fluid)) {
        writer.writeU8(static_cast<uint8_t>(subtype));
    }
    if (version >= OtbmVersion::V2 && (is_stackable || is_splash || is_fluid)) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Count));
        writer.writeU8(static_cast<uint8_t>(subtype));
    }

    // V4: dual write (AttributeMap if non-empty, followed by compatible native tags)
    if (version == OtbmVersion::V4) {
        writeAttributeMapIfNonEmpty(writer, *item, id_to_write, ctx);
    }

    writeNativeChargesAttr(writer, *item, version, items_minor_version, client_version,
                           is_stackable, is_splash, is_fluid, ctx);

    if (const auto aid = resolvePreservedInt32(*item, "aid", item->getActionId(), 0xFFFF);
        aid && *aid > 0 && *aid <= 0xFFFF) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::ActionId));
        writer.writeU16(static_cast<uint16_t>(*aid));
    }
    if (const auto uid = resolvePreservedInt32(*item, "uid", item->getUniqueId(), 0xFFFF);
        uid && *uid > 0 && *uid <= 0xFFFF) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::UniqueId));
        writer.writeU16(static_cast<uint16_t>(*uid));
    }

    writeNativeStringAttr(writer, OtbmAttribute::Text, item->getText(),
                          item->getServerId(), "text", ctx);
    writeNativeStringAttr(writer, OtbmAttribute::Desc, item->getDescription(),
                          item->getServerId(), "description", ctx);

    if (version != OtbmVersion::V5) {
        if (const auto tier = resolvePreservedInt32(*item, "tier", item->getTier(), 0xFF);
            tier && *tier > 0 && *tier <= 0xFF) {
            writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Tier));
            writer.writeU8(static_cast<uint8_t>(*tier));
        }
    }

    writeSpecificItemAttrs(writer, *item, version, ctx);

    if (item->hasOpaqueAttributes()) {
        for (const auto& oa : item->getOpaqueAttributes()) {
            writer.writeU8(oa.attributeId);
            if (!oa.rawBytes.empty()) writer.writeRAW(oa.rawBytes.data(), oa.rawBytes.size());
        }
    }

    const auto& container_items = item->getContainerItems();
    if (!container_items.empty()) {
        if (depth + 1 >= kMaxContainerDepth) {
            if (++ctx.container_depth_exceeded == 1) {
                spdlog::warn("OTBM container depth exceeded max ({}), stopping recursion", kMaxContainerDepth);
            }
        } else {
            for (const auto& contained : container_items) {
                writeItem(writer, contained.get(), version, items_minor_version,
                          client_version, ctx, depth + 1);
            }
        }
    }

    writer.endNode();
    return true;
}

} // namespace MapEditor::IO::OtbmWriterDetail
