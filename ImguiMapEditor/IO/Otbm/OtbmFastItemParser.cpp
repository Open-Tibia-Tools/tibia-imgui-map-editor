#include "OtbmFastReader.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include <cstring>

namespace MapEditor::IO::OtbmFastDetail {
namespace {

constexpr uint8_t kNodeStart = 0xFE;

bool parseAttributeMap(FastPayload &p, Domain::Item &item) {
  uint16_t count = 0;
  if (!p.readU16(count))
    return false;
  for (uint16_t i = 0; i < count; ++i) {
    std::string key;
    if (!p.readString(key))
      return false;
    uint8_t type = 0;
    if (!p.readU8(type))
      return false;
    switch (type) {
    case 1: {
      std::string val;
      if (!p.readLongString(val))
        return false;
      item.setGenericAttribute(key, val);
      break;
    }
    case 2: {
      uint32_t val = 0;
      if (!p.readU32(val))
        return false;
      item.setGenericAttribute(key,
                               static_cast<int64_t>(static_cast<int32_t>(val)));
      break;
    }
    case 3: {
      uint32_t val = 0;
      if (!p.readU32(val))
        return false;
      float f = 0.0f;
      std::memcpy(&f, &val, sizeof(f));
      item.setGenericAttribute(key, static_cast<double>(f));
      break;
    }
    case 4: {
      uint64_t val = 0;
      if (!p.readU64(val))
        return false;
      double d = 0.0;
      std::memcpy(&d, &val, sizeof(d));
      item.setGenericAttribute(key, d);
      break;
    }
    case 5: {
      uint8_t val = 0;
      if (!p.readU8(val))
        return false;
      item.setGenericAttribute(key, val != 0);
      break;
    }
    default:
      return false;
    }
  }
  return true;
}

} // namespace

std::unique_ptr<Domain::Item>
parseItemHeader(FastPayload &p, OtbmVersion version,
                const Domain::ItemDefinitionStore *client_data) {
  uint16_t server_id = 0;
  if (!p.readU16(server_id))
    return nullptr;

  auto item = std::make_unique<Domain::Item>();
  item->setServerId(server_id);
  const Domain::ItemType *type =
      client_data ? client_data->getItemTypeByServerId(server_id) : nullptr;
  if (type) {
    item->setType(type);
    item->setClientId(type->client_id);
  }

  if (version == OtbmVersion::V1) {
    if (!type || type->isStackable() || type->isSplash() ||
        type->isFluidContainer()) {
      uint8_t count = 0;
      if (!p.readU8(count))
        return nullptr;
      item->setSubtype(count);
    }
  }
  return item;
}

bool parseItemAttributes(FastPayload &p, Domain::Item &item,
                         const Domain::ItemDefinitionStore *client_data) {
  uint8_t attr = 0;
  while (p.peekU8(attr)) {
    switch (static_cast<OtbmAttribute>(attr)) {
    case OtbmAttribute::Count:
    case OtbmAttribute::RuneCharges:
    case OtbmAttribute::Charges:
    case OtbmAttribute::ActionId:
    case OtbmAttribute::UniqueId:
    case OtbmAttribute::Text:
    case OtbmAttribute::Desc:
    case OtbmAttribute::TeleportDest:
    case OtbmAttribute::DepotId:
    case OtbmAttribute::HouseDoorId:
    case OtbmAttribute::Tier:
    case OtbmAttribute::PodiumOutfit:
    case OtbmAttribute::AttributeMap:
      p.pos++;
      break;
    default:
      return true;
    }

    switch (static_cast<OtbmAttribute>(attr)) {
    case OtbmAttribute::Count:
    case OtbmAttribute::RuneCharges: {
      uint8_t count = 0;
      if (p.readU8(count))
        item.setSubtype(count);
      break;
    }
    case OtbmAttribute::Charges: {
      uint16_t charges = 0;
      if (p.readU16(charges)) {
        item.setCharges(charges);
        item.setSubtype(charges);
      }
      break;
    }
    case OtbmAttribute::ActionId: {
      uint16_t aid = 0;
      if (p.readU16(aid))
        item.setActionId(aid);
      break;
    }
    case OtbmAttribute::UniqueId: {
      uint16_t uid = 0;
      if (p.readU16(uid))
        item.setUniqueId(uid);
      break;
    }
    case OtbmAttribute::Text: {
      std::string text;
      if (p.readString(text))
        item.setText(text);
      break;
    }
    case OtbmAttribute::Desc: {
      std::string desc;
      if (p.readString(desc))
        item.setDescription(desc);
      break;
    }
    case OtbmAttribute::TeleportDest: {
      uint16_t x = 0, y = 0;
      uint8_t z = 0;
      if (p.readU16(x) && p.readU16(y) && p.readU8(z)) {
        item.setTeleportDestination(Domain::Position(x, y, z));
      }
      break;
    }
    case OtbmAttribute::DepotId: {
      uint16_t depot_id = 0;
      if (p.readU16(depot_id))
        item.setDepotId(depot_id);
      break;
    }
    case OtbmAttribute::HouseDoorId: {
      uint8_t door_id = 0;
      if (p.readU8(door_id))
        item.setDoorId(door_id);
      break;
    }
    case OtbmAttribute::Tier: {
      uint8_t tier = 0;
      if (p.readU8(tier))
        item.setTier(tier);
      break;
    }
    case OtbmAttribute::PodiumOutfit: {
      uint8_t flags, dir, lHead, lBody, lLegs, lFeet, lAddon;
      uint8_t mHead, mBody, mLegs, mFeet;
      uint16_t lookType, lookMount;
      if (!p.readU8(flags) || !p.readU8(dir) || !p.readU16(lookType) ||
          !p.readU8(lHead) || !p.readU8(lBody) || !p.readU8(lLegs) ||
          !p.readU8(lFeet) || !p.readU8(lAddon) || !p.readU16(lookMount) ||
          !p.readU8(mHead) || !p.readU8(mBody) || !p.readU8(mLegs) ||
          !p.readU8(mFeet)) {
        return false;
      }
      item.setGenericAttribute("podium_flags", static_cast<int64_t>(flags));
      item.setGenericAttribute("podium_direction", static_cast<int64_t>(dir));
      item.setGenericAttribute("podium_lookType",
                               static_cast<int64_t>(lookType));
      item.setGenericAttribute("podium_lookHead", static_cast<int64_t>(lHead));
      item.setGenericAttribute("podium_lookBody", static_cast<int64_t>(lBody));
      item.setGenericAttribute("podium_lookLegs", static_cast<int64_t>(lLegs));
      item.setGenericAttribute("podium_lookFeet", static_cast<int64_t>(lFeet));
      item.setGenericAttribute("podium_lookAddon",
                               static_cast<int64_t>(lAddon));
      item.setGenericAttribute("podium_lookMount",
                               static_cast<int64_t>(lookMount));
      item.setGenericAttribute("podium_lookMountHead",
                               static_cast<int64_t>(mHead));
      item.setGenericAttribute("podium_lookMountBody",
                               static_cast<int64_t>(mBody));
      item.setGenericAttribute("podium_lookMountLegs",
                               static_cast<int64_t>(mLegs));
      item.setGenericAttribute("podium_lookMountFeet",
                               static_cast<int64_t>(mFeet));
      break;
    }
    case OtbmAttribute::AttributeMap: {
      if (parseAttributeMap(p, item)) {
        if (const auto *v = item.getGenericAttribute("serverId")) {
          if (const auto *val = std::get_if<int64_t>(v); val && *val > 0) {
            const uint32_t new_id = static_cast<uint32_t>(*val);
            item.setServerId(new_id);
            if (client_data) {
              if (const auto *t = client_data->getItemTypeByServerId(new_id)) {
                item.setType(t);
                item.setClientId(t->client_id);
              }
            }
          }
        }
        if (const auto *v = item.getGenericAttribute("aid")) {
          if (const auto *val = std::get_if<int64_t>(v); val && *val > 0)
            item.setActionId(static_cast<uint16_t>(*val));
        }
        if (const auto *v = item.getGenericAttribute("uid")) {
          if (const auto *val = std::get_if<int64_t>(v); val && *val > 0)
            item.setUniqueId(static_cast<uint16_t>(*val));
        }
        if (const auto *v = item.getGenericAttribute("text")) {
          if (const auto *val = std::get_if<std::string>(v))
            item.setText(*val);
        }
        if (const auto *v = item.getGenericAttribute("desc")) {
          if (const auto *val = std::get_if<std::string>(v))
            item.setDescription(*val);
        }
        if (const auto *v = item.getGenericAttribute("tier")) {
          if (const auto *val = std::get_if<int64_t>(v); val && *val > 0)
            item.setTier(static_cast<uint8_t>(*val));
        }
        if (const auto *v = item.getGenericAttribute("charges")) {
          if (const auto *val = std::get_if<int64_t>(v); val && *val > 0) {
            const uint16_t c = static_cast<uint16_t>(*val);
            item.setCharges(c);
            item.setSubtype(c);
          }
        }
      }
      break;
    }
    default:
      break;
    }
  }
  return true;
}

void parseContainerChildren(const uint8_t *&cur, const uint8_t *end,
                            Domain::Item &parent_item, OtbmVersion otbm_ver,
                            const Domain::ItemDefinitionStore *client_data,
                            std::vector<uint8_t> &scratch, int depth) {
  static constexpr int MAX_DEPTH = 256;
  while (cur < end && *cur == kNodeStart) {
    ++cur;
    FastPayload child = readNodePayload(cur, end, scratch);
    uint8_t child_type = 0;
    if (depth < MAX_DEPTH && child.readU8(child_type) &&
        child_type == static_cast<uint8_t>(OtbmNode::Item)) {
      auto child_item = parseItemHeader(child, otbm_ver, client_data);
      if (child_item) {
        parseItemAttributes(child, *child_item, client_data);
        if (cur < end && *cur == kNodeStart) {
          parseContainerChildren(cur, end, *child_item, otbm_ver, client_data,
                                 scratch, depth + 1);
        }
        parent_item.addContainerItem(std::move(child_item));
      }
    }
    if (!skipRestOfNode(cur, end))
      return;
  }
}

} // namespace MapEditor::IO::OtbmFastDetail
