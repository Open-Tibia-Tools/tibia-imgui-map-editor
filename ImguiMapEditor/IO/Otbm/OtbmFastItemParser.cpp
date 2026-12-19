#include "OtbmFastReader.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "OtbmFastOpaqueParser.h"
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor::IO::OtbmFastDetail {
namespace {

constexpr uint8_t kNodeStart = 0xFE;
constexpr uint8_t kNodeEnd = 0xFF;
constexpr int kMaxContainerDepth = 256;

// OTBM AttributeMap wire types (RME Redux / TFS standard).
enum class AttrMapType : uint8_t {
  String = 1,
  Integer = 2,
  Float = 3,
  Boolean = 4,
  Double = 5,
};

bool parseAttributeMap(FastPayload &p, Domain::Item &item) {
  uint16_t count = 0;
  if (!p.readU16(count)) {
    return false;
  }
  for (uint16_t i = 0; i < count; ++i) {
    std::string key;
    if (!p.readString(key)) {
      return false;
    }
    uint8_t type = 0;
    if (!p.readU8(type)) {
      return false;
    }
    switch (static_cast<AttrMapType>(type)) {
    case AttrMapType::String: {
      std::string val;
      if (!p.readLongString(val)) {
        return false;
      }
      item.setGenericAttribute(key, val);
      break;
    }
    case AttrMapType::Integer: {
      uint32_t val = 0;
      if (!p.readU32(val)) {
        return false;
      }
      item.setGenericAttribute(
          key, static_cast<int64_t>(static_cast<int32_t>(val)));
      break;
    }
    case AttrMapType::Float: {
      uint32_t val = 0;
      if (!p.readU32(val)) {
        return false;
      }
      float f = 0.0f;
      std::memcpy(&f, &val, sizeof(f));
      item.setGenericAttribute(key, static_cast<double>(f));
      break;
    }
    case AttrMapType::Boolean: {
      uint8_t val = 0;
      if (!p.readU8(val)) {
        return false;
      }
      item.setGenericAttribute(key, val != 0);
      break;
    }
    case AttrMapType::Double: {
      uint64_t val = 0;
      if (!p.readU64(val)) {
        return false;
      }
      double d = 0.0;
      std::memcpy(&d, &val, sizeof(d));
      item.setGenericAttribute(key, d);
      break;
    }
    default:
      return false;
    }
  }
  return true;
}

void syncAttributeMapFields(Domain::Item &item,
                            const Domain::ItemDefinitionStore *client_data,
                            std::vector<std::string> &warnings) {
  if (const auto *v = item.getGenericAttribute("serverId")) {
    if (const auto *val = std::get_if<int64_t>(v)) {
      if (*val > 0 &&
          *val <= static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) {
        const uint32_t new_id = static_cast<uint32_t>(*val);
        item.setServerId(new_id);
        const Domain::ItemType *t =
            client_data ? client_data->getItemTypeByServerId(new_id) : nullptr;
        item.setType(t);
        item.setClientId(t ? t->client_id : 0u);
      } else if (*val != 0) {
        appendOtbmWarning(warnings,
                          "AttributeMap 'serverId' out of uint32 range: " +
                              std::to_string(*val));
      }
    }
  }

  auto applyBoundedInt = [&](const char *key, int64_t max_val,
                             auto &&setter) {
    if (const auto *v = item.getGenericAttribute(key)) {
      if (const auto *val = std::get_if<int64_t>(v)) {
        if (*val > 0 && *val <= max_val) {
          setter(*val);
        } else if (*val < 0 || *val > max_val) {
          appendOtbmWarning(warnings,
                            std::string("AttributeMap '") + key + "' value " +
                                std::to_string(*val) + " out of range [0.." +
                                std::to_string(max_val) +
                                "] on item " +
                                std::to_string(item.getServerId()) +
                                "; preserving full value in generic_attributes");
        }
      }
    }
  };

  applyBoundedInt("aid", 65535, [&](int64_t val) {
    item.setActionId(static_cast<uint16_t>(val));
  });
  applyBoundedInt("uid", 65535, [&](int64_t val) {
    item.setUniqueId(static_cast<uint16_t>(val));
  });
  applyBoundedInt("tier", 255, [&](int64_t val) {
    item.setTier(static_cast<uint8_t>(val));
  });
  applyBoundedInt("charges", 65535, [&](int64_t val) {
    const uint16_t c = static_cast<uint16_t>(val);
    item.setCharges(c);
    item.setSubtype(c);
  });

  if (const auto *v = item.getGenericAttribute("text")) {
    if (const auto *val = std::get_if<std::string>(v)) {
      item.setText(*val);
    }
  }
  if (const auto *v = item.getGenericAttribute("desc")) {
    if (const auto *val = std::get_if<std::string>(v)) {
      item.setDescription(*val);
    }
  }
}

bool readPodiumOutfit(FastPayload &p, Domain::Item &item) {
  uint8_t flags = 0, dir = 0, lHead = 0, lBody = 0, lLegs = 0, lFeet = 0;
  uint8_t lAddon = 0, mHead = 0, mBody = 0, mLegs = 0, mFeet = 0;
  uint16_t lookType = 0, lookMount = 0;
  if (!p.readU8(flags) || !p.readU8(dir) || !p.readU16(lookType) ||
      !p.readU8(lHead) || !p.readU8(lBody) || !p.readU8(lLegs) ||
      !p.readU8(lFeet) || !p.readU8(lAddon) || !p.readU16(lookMount) ||
      !p.readU8(mHead) || !p.readU8(mBody) || !p.readU8(mLegs) ||
      !p.readU8(mFeet)) {
    return false;
  }
  item.setGenericAttribute("podium_flags", static_cast<int64_t>(flags));
  item.setGenericAttribute("podium_direction", static_cast<int64_t>(dir));
  item.setGenericAttribute("podium_lookType", static_cast<int64_t>(lookType));
  item.setGenericAttribute("podium_lookHead", static_cast<int64_t>(lHead));
  item.setGenericAttribute("podium_lookBody", static_cast<int64_t>(lBody));
  item.setGenericAttribute("podium_lookLegs", static_cast<int64_t>(lLegs));
  item.setGenericAttribute("podium_lookFeet", static_cast<int64_t>(lFeet));
  item.setGenericAttribute("podium_lookAddon", static_cast<int64_t>(lAddon));
  item.setGenericAttribute("podium_lookMount", static_cast<int64_t>(lookMount));
  item.setGenericAttribute("podium_lookMountHead",
                           static_cast<int64_t>(mHead));
  item.setGenericAttribute("podium_lookMountBody",
                           static_cast<int64_t>(mBody));
  item.setGenericAttribute("podium_lookMountLegs",
                           static_cast<int64_t>(mLegs));
  item.setGenericAttribute("podium_lookMountFeet",
                           static_cast<int64_t>(mFeet));
  return true;
}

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
                         const Domain::ItemDefinitionStore *client_data,
                         std::vector<std::string> &warnings) {
  uint8_t attr = 0;
  while (p.readU8(attr)) {
    switch (static_cast<OtbmAttribute>(attr)) {
    case OtbmAttribute::Count: {
      uint8_t count = 0;
      if (!p.readU8(count)) {
        return false;
      }
      item.setSubtype(count);
      break;
    }
    case OtbmAttribute::RuneCharges: {
      uint8_t count = 0;
      if (!p.readU8(count)) {
        return false;
      }
      item.setSubtype(count);
      const Domain::ItemType *type = item.getType();
      if (!type || !type->isStackable()) {
        item.setCharges(count);
      }
      break;
    }
    case OtbmAttribute::Charges: {
      uint16_t charges = 0;
      if (!p.readU16(charges)) {
        return false;
      }
      item.setCharges(charges);
      item.setSubtype(charges);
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
      uint8_t tier = 0;
      if (!p.readU8(tier)) {
        return false;
      }
      item.setTier(tier);
      break;
    }
    case OtbmAttribute::PodiumOutfit: {
      if (!readPodiumOutfit(p, item)) {
        appendOtbmWarning(warnings, "Truncated PodiumOutfit attribute on item " +
                                        std::to_string(item.getServerId()));
        return false;
      }
      break;
    }
    case OtbmAttribute::Duration:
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
    case OtbmAttribute::AttributeMap: {
      if (!parseAttributeMap(p, item)) {
        appendOtbmWarning(warnings, "Failed to parse AttributeMap on item " +
                                        std::to_string(item.getServerId()));
        return false;
      }
      syncAttributeMapFields(item, client_data, warnings);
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

    if (!parseItemAttributes(child, *child_item, client_data, warnings)) {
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
                                  scratch, warnings, depth + 1)) {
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
