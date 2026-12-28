#include "OtbmFastReader.h"
#include "Domain/FluidColorMap.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "IO/Otbm/OtbmItemAttrCodec.h"
#include "OtbmFastOpaqueParser.h"
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace MapEditor::IO::OtbmFastDetail {
namespace {

constexpr uint8_t kNodeStart = 0xFE;
constexpr uint8_t kNodeEnd = 0xFF;
constexpr int kMaxContainerDepth = 256;

} // namespace

std::unique_ptr<Domain::Item>
parseItemHeader(FastPayload &p, OtbmVersion version,
                const Domain::ItemDefinitionStore *client_data) {
  uint16_t server_id = 0;
  if (!p.readU16(server_id)) {
    return nullptr;
  }

  auto item = std::make_unique<Domain::Item>(server_id);
  const Domain::ItemType *type =
      client_data ? client_data->getItemTypeByServerId(server_id) : nullptr;
  if (type) {
    item->setType(type);
    item->setClientId(type->client_id);
    // Empty fluid containers / splashes default to LIQUID_NONE (0) when
    // OTBM_ATTR_COUNT is absent (matching all 7 servers).
    if (type->isFluidContainer() || type->isSplash()) {
      item->setSubtype(Domain::LIQUID_NONE);
    }
  }

  if (version == OtbmVersion::V1 && type != nullptr &&
      (type->isStackable() || type->isSplash() || type->isFluidContainer())) {
    uint8_t count = 0;
    if (!p.readU8(count)) {
      return nullptr;
    }
    item->setSubtype(count);
  }
  return item;
}

bool parseItemAttributes(FastPayload &p, Domain::Item &item,
                         const Domain::ItemDefinitionStore * /*client_data*/,
                         const Domain::EffectiveFormatRules &rules,
                         std::vector<std::string> &warnings) {
  uint8_t attr = 0;
  while (p.readU8(attr)) {
    if (!rules.custom_native_attrs.empty()) {
      const auto custom_status = OtbmItemAttrCodec::tryReadCustomNativeAttr(
          p, attr, item, rules, warnings);
      if (custom_status == OtbmItemAttrCodec::CustomAttrReadStatus::Consumed) {
        continue;
      }
      if (custom_status == OtbmItemAttrCodec::CustomAttrReadStatus::Truncated) {
        return false;
      }
    }

    switch (static_cast<OtbmAttribute>(attr)) {
    case OtbmAttribute::Count: {
      uint8_t count = 0;
      if (!p.readU8(count)) {
        return false;
      }
      const Domain::ItemType *type = item.getType();
      if (type && type->isStackable() && count == 0u) {
        count = 1u;
      }
      item.setSubtype(count);
      if (type && !type->isStackable() && !type->isFluidContainer() &&
          !type->isSplash() && type->hasCharges()) {
        item.setCharges(count);
      }
      break;
    }
    case OtbmAttribute::RuneCharges: {
      uint8_t count = 0;
      if (!p.readU8(count)) {
        return false;
      }
      const Domain::ItemType *type = item.getType();
      if (type && type->isStackable()) {
        item.setSubtype(count == 0u ? uint8_t{1u} : count);
      } else {
        item.setSubtype(count);
        item.setCharges(count);
      }
      break;
    }
    case OtbmAttribute::Charges: {
      uint16_t charges = 0;
      if (!p.readU16(charges)) {
        return false;
      }
      const Domain::ItemType *type = item.getType();
      if (type && type->isStackable()) {
        item.setSubtype(charges == 0u ? uint16_t{1u} : charges);
      } else {
        item.setCharges(charges);
        item.setSubtype(charges);
      }
      break;
    }
    case OtbmAttribute::ActionId: {
      uint16_t aid = 0;
      if (!p.readU16(aid)) {
        return false;
      }
      item.setActionId(aid);
      break;
    }
    case OtbmAttribute::UniqueId: {
      uint16_t uid = 0;
      if (!p.readU16(uid)) {
        return false;
      }
      item.setUniqueId(uid);
      break;
    }
    case OtbmAttribute::Text: {
      std::string text;
      if (!p.readString(text)) {
        return false;
      }
      item.setText(text);
      break;
    }
    case OtbmAttribute::Desc: {
      std::string desc;
      if (!p.readString(desc)) {
        return false;
      }
      item.setDescription(desc);
      break;
    }
    case OtbmAttribute::TeleportDest: {
      uint16_t x = 0, y = 0;
      uint8_t z = 0;
      if (!p.readU16(x) || !p.readU16(y) || !p.readU8(z)) {
        return false;
      }
      item.setTeleportDestination(Domain::Position(x, y, z));
      break;
    }
    case OtbmAttribute::DepotId: {
      uint16_t depot_id = 0;
      if (!p.readU16(depot_id)) {
        return false;
      }
      if (depot_id > 255u) {
        appendOtbmWarning(warnings, "Item " +
                                        std::to_string(item.getServerId()) +
                                        " has depot_id " +
                                        std::to_string(depot_id) + " > 255");
      }
      item.setDepotId(depot_id);
      break;
    }
    case OtbmAttribute::HouseDoorId: {
      uint8_t door_id = 0;
      if (!p.readU8(door_id)) {
        return false;
      }
      item.setDoorId(door_id);
      break;
    }
    case OtbmAttribute::Tier: {
      if (!rules.allowsItemAttr(Domain::ItemAttrMask::Tier)) {
        constexpr size_t kTierPayloadBytes = sizeof(uint8_t);
        if (p.remaining() < kTierPayloadBytes) {
          appendOtbmWarning(warnings, "Truncated Tier attribute on item " +
                                          std::to_string(item.getServerId()));
          return false;
        }
        Domain::OpaqueTileAttribute oa;
        oa.attributeId = attr;
        oa.rawBytes.assign(p.data + p.pos, p.data + p.pos + kTierPayloadBytes);
        p.pos += kTierPayloadBytes;
        item.addOpaqueAttribute(std::move(oa));
        appendOtbmWarning(
            warnings, "Item attribute 41 (Tier) not enabled for target format on item " +
                          std::to_string(item.getServerId()) +
                          "; preserved opaque payload");
        break;
      }
      uint8_t tier = 0;
      if (!p.readU8(tier)) {
        return false;
      }
      item.setTier(tier);
      break;
    }
    case OtbmAttribute::PodiumOutfit: {
      if (!rules.allowsItemAttr(Domain::ItemAttrMask::PodiumOutfit)) {
        constexpr size_t kPodiumOutfitPayloadBytes = 15u;
        if (p.remaining() < kPodiumOutfitPayloadBytes) {
          appendOtbmWarning(warnings, "Truncated PodiumOutfit attribute on item " +
                                          std::to_string(item.getServerId()));
          return false;
        }
        Domain::OpaqueTileAttribute oa;
        oa.attributeId = attr;
        oa.rawBytes.assign(p.data + p.pos,
                           p.data + p.pos + kPodiumOutfitPayloadBytes);
        p.pos += kPodiumOutfitPayloadBytes;
        item.addOpaqueAttribute(std::move(oa));
        appendOtbmWarning(
            warnings, "Item attribute 40 (PodiumOutfit) not enabled for target format on item " +
                          std::to_string(item.getServerId()) +
                          "; preserved opaque payload");
        break;
      }
      if (!OtbmItemAttrCodec::readPodiumOutfitAttr40(p, item)) {
        appendOtbmWarning(warnings, "Truncated PodiumOutfit attribute on item " +
                                        std::to_string(item.getServerId()));
        return false;
      }
      break;
    }
    case OtbmAttribute::Duration: {
      uint32_t duration = 0;
      if (!p.readU32(duration)) {
        appendOtbmWarning(warnings, "Truncated Duration attribute on item " +
                                        std::to_string(item.getServerId()));
        return false;
      }
      item.setDuration(duration);
      break;
    }
    case OtbmAttribute::DecayingState:
    case OtbmAttribute::WrittenDate:
    case OtbmAttribute::WrittenBy:
    case OtbmAttribute::SleeperGuid:
    case OtbmAttribute::SleepStart: {
      if (!readKnownOpaqueItemAttr(p, attr, item)) {
        appendOtbmWarning(warnings, "Truncated item attribute " +
                                        std::to_string(attr) + " on item " +
                                        std::to_string(item.getServerId()));
        return false;
      }
      break;
    }
    default: {
      Domain::OpaqueTileAttribute oa;
      oa.attributeId = attr;
      const size_t rem = p.remaining();
      oa.rawBytes.resize(rem);
      if (rem > 0) {
        std::memcpy(oa.rawBytes.data(), p.data + p.pos, rem);
        p.pos = p.size;
      }
      item.addOpaqueAttribute(std::move(oa));
      appendOtbmWarning(warnings,
                        "Unknown OTBM item attribute " + std::to_string(attr) +
                            " on item " + std::to_string(item.getServerId()) +
                            "; preserved " + std::to_string(rem) +
                            " trailing byte(s)");
      return true;
    }
    }
  }
  return true;
}

bool parseContainerChildren(const uint8_t *&cur, const uint8_t *end,
                            Domain::Item &parent_item, OtbmVersion otbm_ver,
                            const Domain::ItemDefinitionStore *client_data,
                            const Domain::EffectiveFormatRules &rules,
                            std::vector<uint8_t> &scratch,
                            std::vector<std::string> &warnings, int depth) {
  while (cur < end && *cur == kNodeStart) {
    if (depth >= kMaxContainerDepth) {
      appendOtbmWarning(warnings, "Container depth limit (" +
                                      std::to_string(kMaxContainerDepth) +
                                      ") exceeded on item " +
                                      std::to_string(parent_item.getServerId()));
      return false;
    }

    const uint8_t *child_start = cur;
    ++cur;
    FastPayload child = readNodePayload(cur, end, scratch);
    uint8_t child_type = 0;
    if (!child.readU8(child_type) ||
        child_type != static_cast<uint8_t>(OtbmNode::Item)) {
      appendOtbmWarning(warnings,
                        "Non-item child node " + std::to_string(child_type) +
                            " inside container item " +
                            std::to_string(parent_item.getServerId()));
      return false;
    }

    auto child_item = parseItemHeader(child, otbm_ver, client_data);
    if (!child_item) {
      appendOtbmWarning(warnings, "Truncated child item header inside container " +
                                      std::to_string(parent_item.getServerId()));
      return false;
    }

    if (!parseItemAttributes(child, *child_item, client_data, rules,
                             warnings)) {
      return false;
    }

    if (child_item->getType() == nullptr) {
      Domain::OpaqueChildNode child_raw;
      if (!captureOpaqueNodeFromStart(child_start, end, scratch, child_raw,
                                      &cur)) {
        return false;
      }
      child_item->setInvalidOtbmData(Domain::InvalidOtbmItemData{
          Domain::InvalidOtbmItemKind::MissingItem, {}, std::move(child_raw)});
      parent_item.addContainerItem(std::move(child_item));
      continue;
    }

    if (cur < end && *cur == kNodeStart) {
      if (!parseContainerChildren(cur, end, *child_item, otbm_ver, client_data,
                                  rules, scratch, warnings, depth + 1)) {
        return false;
      }
    }
    if (cur >= end || *cur != kNodeEnd) {
      return false;
    }
    ++cur;
    parent_item.addContainerItem(std::move(child_item));
  }
  return true;
}

} // namespace MapEditor::IO::OtbmFastDetail
