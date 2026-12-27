#include "OtbmItemAttrCodec.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmFastOpaqueParser.h"
#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace MapEditor::IO::OtbmItemAttrCodec {
namespace {

using Domain::CustomAttrWireFormat;
using Domain::CustomItemAttrRule;
using Domain::EffectiveFormatRules;
using Domain::Item;
using Domain::PodiumData;
using Domain::PodiumWireEncoding;
using OtbmWriterDetail::ConversionContext;

// Standard OTBM AttributeMap (128) wire types (RME Redux / TFS / Canary)
enum class WireAttrType : uint8_t {
  String = 1,
  Integer = 2,
  Float = 3,
  Boolean = 4,
  Double = 5,
};

struct AttrMapEntry {
  std::string key;
  std::string str_value;
  uint32_t int_value = 0;
  double double_value = 0.0;
  WireAttrType type = WireAttrType::Integer;
};

constexpr std::array<std::string_view, 14> kCanaryPodiumKeys = {
    "PodiumVisible", "LookDirection", "LookType",      "LookTypeEx",
    "LookHead",      "LookBody",      "LookLegs",      "LookFeet",
    "LookAddons",    "LookMount",     "LookMountHead", "LookMountBody",
    "LookMountLegs", "LookMountFeet",
};

[[nodiscard]] bool isCanaryPodiumKey(std::string_view key) noexcept {
  return std::find(kCanaryPodiumKeys.begin(), kCanaryPodiumKeys.end(), key) !=
         kCanaryPodiumKeys.end();
}

[[nodiscard]] bool isMirroredAttributeMapKey(std::string_view key) noexcept {
  return key == "serverId" || key == "aid" || key == "uid" || key == "text" ||
         key == "desc" || key == "tier" || key == "charges";
}

[[nodiscard]] bool hasCustomAttrRuleForKey(const EffectiveFormatRules &rules,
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

void appendPodiumAttributeMapEntries(std::vector<AttrMapEntry> &entries,
                                     const PodiumData &podium) {
  auto pushInt = [&entries](const char *key, int32_t v) {
    entries.push_back(
        {key, {}, static_cast<uint32_t>(v), 0.0, WireAttrType::Integer});
  };
  pushInt("PodiumVisible", podium.show_platform ? 1 : 0);
  pushInt("LookDirection", static_cast<int32_t>(podium.direction));

  if (podium.show_outfit && (podium.look_type > 0 || podium.look_type_ex > 0)) {
    if (podium.look_type > 0) {
      pushInt("LookType", static_cast<int32_t>(podium.look_type));
    }
    if (podium.look_type_ex > 0) {
      pushInt("LookTypeEx", static_cast<int32_t>(podium.look_type_ex));
    }
    pushInt("LookHead", static_cast<int32_t>(podium.look_head));
    pushInt("LookBody", static_cast<int32_t>(podium.look_body));
    pushInt("LookLegs", static_cast<int32_t>(podium.look_legs));
    pushInt("LookFeet", static_cast<int32_t>(podium.look_feet));
    pushInt("LookAddons", static_cast<int32_t>(podium.look_addon));
  }

  if (podium.show_mount && podium.look_mount > 0) {
    pushInt("LookMount", static_cast<int32_t>(podium.look_mount));
    pushInt("LookMountHead", static_cast<int32_t>(podium.mount_head));
    pushInt("LookMountBody", static_cast<int32_t>(podium.mount_body));
    pushInt("LookMountLegs", static_cast<int32_t>(podium.mount_legs));
    pushInt("LookMountFeet", static_cast<int32_t>(podium.mount_feet));
  }
}

std::vector<AttrMapEntry>
buildAttributeMapEntries(const Item &item, uint32_t effective_server_id,
                         ConversionContext &ctx) {
  std::vector<AttrMapEntry> entries;
  const EffectiveFormatRules &rules = ctx.rules;

  auto pushInt = [&entries](const char *key, int32_t v) {
    entries.push_back(
        {key, {}, static_cast<uint32_t>(v), 0.0, WireAttrType::Integer});
  };

  if (effective_server_id > 0xFFFFu) {
    entries.push_back(
        {"serverId", {}, effective_server_id, 0.0, WireAttrType::Integer});
  }

  // Only overflowed aid/uid/charges go into AttributeMap (normal values emit natively).
  if (const auto aid =
          resolvePreservedInt32(item, "aid", item.getActionId(), 0xFFFF);
      aid && (*aid < 0 || *aid > 0xFFFF)) {
    pushInt("aid", *aid);
  }
  if (const auto uid =
          resolvePreservedInt32(item, "uid", item.getUniqueId(), 0xFFFF);
      uid && (*uid < 0 || *uid > 0xFFFF)) {
    pushInt("uid", *uid);
  }
  if (const auto chg =
          resolvePreservedInt32(item, "charges", item.getCharges(), 0xFFFF);
      chg && (*chg < 0 || *chg > 0xFFFF)) {
    pushInt("charges", *chg);
  }

  if (rules.encode_desc_in_attribute_map && !item.getDescription().empty()) {
    entries.push_back(
        {"desc", item.getDescription(), 0, 0.0, WireAttrType::String});
  }

  if (const auto tier =
          resolvePreservedInt32(item, "tier", item.getTier(), 0xFF);
      tier && *tier != 0) {
    if (rules.encode_tier_in_attribute_map || *tier < 0 || *tier > 0xFF) {
      pushInt("tier", *tier);
    }
  }

  const bool project_podium =
      rules.podium_encoding == PodiumWireEncoding::CanaryAttributeMap128 &&
      item.hasPodiumOutfit() && item.getPodiumData() != nullptr;
  if (project_podium) {
    appendPodiumAttributeMapEntries(entries, *item.getPodiumData());
  }

  for (const auto &[key, val] : item.getGenericAttributes()) {
    if (key.size() > 0xFFFFu) {
      if (++ctx.invalid_generic_attrs == 1) {
        spdlog::warn("Generic attribute key exceeds 65535 bytes ({}), skipping",
                     key.size());
      }
      continue;
    }
    if (isMirroredAttributeMapKey(key) ||
        (project_podium && isCanaryPodiumKey(key)) ||
        hasCustomAttrRuleForKey(rules, key)) {
      continue;
    }

    if (const auto *s = std::get_if<std::string>(&val)) {
      entries.push_back({key, *s, 0, 0.0, WireAttrType::String});
    } else if (const auto *iv = std::get_if<int64_t>(&val)) {
      if (*iv < INT32_MIN || *iv > INT32_MAX) {
        if (++ctx.invalid_generic_attrs == 1) {
          spdlog::warn(
              "Generic attribute '{}' value {} out of INT32 range, skipping",
              key, *iv);
        }
        continue;
      }
      entries.push_back({key,
                         {},
                         static_cast<uint32_t>(static_cast<int32_t>(*iv)),
                         0.0,
                         WireAttrType::Integer});
    } else if (const auto *fv = std::get_if<float>(&val)) {
      uint32_t raw = 0;
      std::memcpy(&raw, fv, sizeof(raw));
      entries.push_back({key, {}, raw, 0.0, WireAttrType::Float});
    } else if (const auto *bv = std::get_if<bool>(&val)) {
      entries.push_back({key, {}, *bv ? 1u : 0u, 0.0, WireAttrType::Boolean});
    } else if (const auto *dv = std::get_if<double>(&val)) {
      entries.push_back({key, {}, 0, *dv, WireAttrType::Double});
    }
  }

  if (entries.size() > 0xFFFFu) {
    if (++ctx.truncated_attr_maps == 1) {
      spdlog::warn(
          "OTBM item {} AttributeMap has {} entries; truncating to 65535",
          item.getServerId(), entries.size());
    }
    entries.resize(0xFFFFu);
  }
  return entries;
}

bool parseRawAttributeMap(FastPayload &p, Item &item) {
  uint16_t count = 0;
  if (!p.readU16(count)) {
    return false;
  }
  for (uint16_t i = 0; i < count; ++i) {
    std::string key;
    uint8_t type = 0;
    if (!p.readString(key) || !p.readU8(type)) {
      return false;
    }
    switch (static_cast<WireAttrType>(type)) {
    case WireAttrType::String: {
      std::string val;
      if (!p.readLongString(val)) {
        return false;
      }
      item.setGenericAttribute(key, val);
      break;
    }
    case WireAttrType::Integer: {
      uint32_t val = 0;
      if (!p.readU32(val)) {
        return false;
      }
      item.setGenericAttribute(
          key, static_cast<int64_t>(static_cast<int32_t>(val)));
      break;
    }
    case WireAttrType::Float: {
      uint32_t val = 0;
      if (!p.readU32(val)) {
        return false;
      }
      float f = 0.0f;
      std::memcpy(&f, &val, sizeof(f));
      item.setGenericAttribute(key, f);
      break;
    }
    case WireAttrType::Boolean: {
      uint8_t val = 0;
      if (!p.readU8(val)) {
        return false;
      }
      item.setGenericAttribute(key, val != 0);
      break;
    }
    case WireAttrType::Double: {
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

void projectCanaryPodiumFromAttributeMap(Item &item,
                                         const EffectiveFormatRules &rules,
                                         bool explicit_rules) {
  const bool has_podium = std::any_of(
      kCanaryPodiumKeys.begin(), kCanaryPodiumKeys.end(),
      [&item](std::string_view key) { return item.hasGenericAttribute(key); });
  if (!has_podium) {
    return;
  }

  PodiumData podium{};
  podium.direction =
      explicit_rules ? rules.default_podium_direction : uint8_t{2};
  podium.show_platform = true;

  auto readInt = [&](std::string_view key) -> std::optional<int64_t> {
    if (const auto *attr = item.getGenericAttribute(key)) {
      if (const auto *iv = std::get_if<int64_t>(attr)) {
        return *iv;
      }
      if (const auto *bv = std::get_if<bool>(attr)) {
        return *bv ? 1 : 0;
      }
    }
    return std::nullopt;
  };
  auto copyU8 = [&](std::string_view key, uint8_t &dst, int64_t max_v = 0xFF) {
    if (const auto v = readInt(key); v && *v >= 0 && *v <= max_v) {
      dst = static_cast<uint8_t>(*v);
    }
  };
  auto copyU16 = [&](std::string_view key, uint16_t &dst) {
    if (const auto v = readInt(key); v && *v >= 0 && *v <= 0xFFFF) {
      dst = static_cast<uint16_t>(*v);
    }
  };

  if (const auto v = readInt("PodiumVisible")) {
    podium.show_platform = (*v != 0);
  }
  copyU8("LookDirection", podium.direction, 3);
  copyU16("LookType", podium.look_type);
  copyU16("LookTypeEx", podium.look_type_ex);
  copyU8("LookHead", podium.look_head);
  copyU8("LookBody", podium.look_body);
  copyU8("LookLegs", podium.look_legs);
  copyU8("LookFeet", podium.look_feet);
  copyU8("LookAddons", podium.look_addon);
  copyU16("LookMount", podium.look_mount);
  copyU8("LookMountHead", podium.mount_head);
  copyU8("LookMountBody", podium.mount_body);
  copyU8("LookMountLegs", podium.mount_legs);
  copyU8("LookMountFeet", podium.mount_feet);

  podium.show_outfit = (podium.look_type > 0 || podium.look_type_ex > 0);
  podium.show_mount = (podium.look_mount > 0);
  item.setPodiumData(podium);

  for (std::string_view key : kCanaryPodiumKeys) {
    item.eraseGenericAttribute(key);
  }
}

} // namespace

OtbmStringCheck
inspectOtbmString(std::string_view value,
                  const EffectiveFormatRules &rules) noexcept {
  OtbmStringCheck check;
  check.exceeds_wire_u16 = (value.size() > 0xFFFFu);
  if (rules.max_string_bytes < 0xFFFFu) {
    check.exceeds_server_limit = (value.size() >= rules.max_string_bytes);
  }
  if (rules.warns_on_non_utf8_0xfd) {
    for (char c : value) {
      if (static_cast<uint8_t>(c) >= 0xFDu) {
        check.has_raw_0xfd_to_0xff = true;
        break;
      }
    }
  }
  return check;
}

void recordItemStringDiagnostics(const OtbmStringCheck &check, uint32_t item_id,
                                 const char *label, size_t size,
                                 ConversionContext &ctx) {
  if (check.exceeds_wire_u16) {
    ctx.diagnostics.oversized_strings++;
    if (++ctx.oversized_item_strings == 1) {
      spdlog::warn("OTBM item {} {} exceeds 65535 bytes ({}), omitting",
                   item_id, label, size);
    }
  } else if (check.exceeds_server_limit) {
    ctx.diagnostics.oversized_strings++;
    if (ctx.diagnostics.oversized_strings == 1) {
      spdlog::warn("OTBM item {} {} ({} bytes) >= server string limit ({})",
                   item_id, label, size, ctx.rules.max_string_bytes);
    }
  }
  if (check.has_raw_0xfd_to_0xff) {
    ctx.diagnostics.non_utf8_0xfd_strings++;
    if (ctx.diagnostics.non_utf8_0xfd_strings == 1) {
      spdlog::warn("OTBM item {} {} contains raw 0xFD..0xFF bytes", item_id,
                   label);
    }
  }
}

std::optional<int32_t> resolvePreservedInt32(const Item &item,
                                             std::string_view key,
                                             uint32_t typed_val,
                                             int64_t max_native) noexcept {
  if (const auto *attr = item.getGenericAttribute(key)) {
    if (const auto *v = std::get_if<int64_t>(attr)) {
      const bool overflows_native = (*v < 0 || *v > max_native);
      const uint32_t truncated_narrow =
          static_cast<uint32_t>(*v) & static_cast<uint32_t>(max_native);
      if (overflows_native &&
          (typed_val == 0u || truncated_narrow == typed_val) &&
          *v >= INT32_MIN && *v <= INT32_MAX) {
        return static_cast<int32_t>(*v);
      }
    }
  }
  return typed_val > 0u
             ? std::optional<int32_t>(static_cast<int32_t>(typed_val))
             : std::nullopt;
}

void writeAttributeMapIfNonEmpty(NodeFileWriteHandle &writer, const Item &item,
                                 uint32_t effective_server_id,
                                 ConversionContext &ctx) {
  const auto entries =
      buildAttributeMapEntries(item, effective_server_id, ctx);
  if (entries.empty()) {
    return;
  }

  writer.writeU8(static_cast<uint8_t>(OtbmAttribute::AttributeMap));
  writer.writeU16(static_cast<uint16_t>(entries.size()));
  for (const auto &entry : entries) {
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

void countOmittedGenericAttrs(const Item &item, ConversionContext &ctx) {
  const EffectiveFormatRules &rules = ctx.rules;
  for (const auto &[key, val] : item.getGenericAttributes()) {
    if (hasCustomAttrRuleForKey(rules, key) || key == "serverId" ||
        key == "text" || key == "desc" || key == "tier") {
      continue;
    }
    if (key == "aid" || key == "uid" || key == "charges") {
      if (const auto *v = std::get_if<int64_t>(&val);
          v && (*v < 0 || *v > 0xFFFF)) {
        ctx.diagnostics.omitted_incompatible_item_attrs++;
      }
      continue;
    }
    ctx.diagnostics.omitted_incompatible_item_attrs++;
  }
}

bool parseAndSyncAttributeMap(FastPayload &p, Item &item,
                              const Domain::ItemDefinitionStore *client_data,
                              const EffectiveFormatRules &rules,
                              bool explicit_rules,
                              std::vector<std::string> &warnings) {
  if (!parseRawAttributeMap(p, item)) {
    OtbmFastDetail::appendOtbmWarning(
        warnings, "Failed to parse AttributeMap on item " +
                      std::to_string(item.getServerId()));
    return false;
  }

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
        OtbmFastDetail::appendOtbmWarning(
            warnings, "AttributeMap 'serverId' out of uint32 range: " +
                          std::to_string(*val));
      }
    }
  }

  auto applyBoundedInt = [&](const char *key, int64_t max_val, auto &&setter) {
    if (const auto *v = item.getGenericAttribute(key)) {
      if (const auto *val = std::get_if<int64_t>(v)) {
        if (*val > 0 && *val <= max_val) {
          setter(*val);
        } else if (*val < 0 || *val > max_val) {
          OtbmFastDetail::appendOtbmWarning(
              warnings, std::string("AttributeMap '") + key + "' value " +
                            std::to_string(*val) + " out of range [0.." +
                            std::to_string(max_val) + "] on item " +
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

  projectCanaryPodiumFromAttributeMap(item, rules, explicit_rules);
  return true;
}

void writePodiumOutfitAttr40(NodeFileWriteHandle &writer, const Item &item) {
  const PodiumData *podium = item.getPodiumData();
  if (!podium) {
    return;
  }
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

bool readPodiumOutfitAttr40(FastPayload &p, Item &item) {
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
  PodiumData podium{
      .direction = dir,
      .show_platform = (flags & (1u << 0)) != 0,
      .show_outfit = (flags & (1u << 1)) != 0,
      .show_mount = (flags & (1u << 2)) != 0,
      .look_type = lookType,
      .look_type_ex = 0,
      .look_head = lHead,
      .look_body = lBody,
      .look_legs = lLegs,
      .look_feet = lFeet,
      .look_addon = lAddon,
      .look_mount = lookMount,
      .mount_head = mHead,
      .mount_body = mBody,
      .mount_legs = mLegs,
      .mount_feet = mFeet,
  };
  item.setPodiumData(podium);
  return true;
}

void writeCustomNativeAttrs(NodeFileWriteHandle &writer, const Item &item,
                            ConversionContext &ctx,
                            std::vector<uint8_t> &emitted_opaque_wire_ids) {
  const EffectiveFormatRules &rules = ctx.rules;
  for (const auto &rule : rules.custom_native_attrs) {
    if (rule.generic_key.empty()) {
      if (!item.hasOpaqueAttributes()) {
        continue;
      }
      for (const auto &oa : item.getOpaqueAttributes()) {
        if (oa.attributeId == rule.wire_id) {
          writer.writeU8(oa.attributeId);
          if (!oa.rawBytes.empty()) {
            writer.writeRAW(oa.rawBytes.data(), oa.rawBytes.size());
          }
          emitted_opaque_wire_ids.push_back(rule.wire_id);
        }
      }
      continue;
    }

    const auto *val = item.getGenericAttribute(rule.generic_key);
    if (!val) {
      continue;
    }

    auto readUnsigned = [&](uint64_t max_v) -> std::optional<uint64_t> {
      if (const auto *iv = std::get_if<int64_t>(val)) {
        if (*iv >= 0 && static_cast<uint64_t>(*iv) <= max_v) {
          return static_cast<uint64_t>(*iv);
        }
      } else if (const auto *bv = std::get_if<bool>(val)) {
        return *bv ? 1u : 0u;
      }
      ctx.invalid_generic_attrs++;
      return std::nullopt;
    };

    switch (rule.format) {
    case CustomAttrWireFormat::U8:
      if (const auto v = readUnsigned(0xFFu)) {
        writer.writeU8(rule.wire_id);
        writer.writeU8(static_cast<uint8_t>(*v));
      }
      break;
    case CustomAttrWireFormat::U16:
      if (const auto v = readUnsigned(0xFFFFu)) {
        writer.writeU8(rule.wire_id);
        writer.writeU16(static_cast<uint16_t>(*v));
      }
      break;
    case CustomAttrWireFormat::U32:
      if (const auto v = readUnsigned(0xFFFFFFFFu)) {
        writer.writeU8(rule.wire_id);
        writer.writeU32(static_cast<uint32_t>(*v));
      }
      break;
    case CustomAttrWireFormat::StringU16:
      if (const auto *s = std::get_if<std::string>(val)) {
        const OtbmStringCheck check = inspectOtbmString(*s, rules);
        recordItemStringDiagnostics(check, item.getServerId(),
                                    "custom attribute", s->size(), ctx);
        if (!check.exceeds_wire_u16) {
          writer.writeU8(rule.wire_id);
          writer.writeString(*s);
        }
      } else {
        ctx.invalid_generic_attrs++;
      }
      break;
    }
  }
}

CustomAttrReadStatus tryReadCustomNativeAttr(FastPayload &p, uint8_t attr,
                                             Item &item,
                                             const EffectiveFormatRules &rules,
                                             std::vector<std::string> &warnings) {
  const CustomItemAttrRule *matched = nullptr;
  for (const auto &rule : rules.custom_native_attrs) {
    if (rule.wire_id == attr) {
      matched = &rule;
      break;
    }
  }
  if (!matched) {
    return CustomAttrReadStatus::NotMatched;
  }

  auto storeOrOpaque = [&](const uint8_t *raw_start, size_t raw_len,
                           const Domain::ExtendedAttributes::AttributeValue &v) {
    if (matched->generic_key.empty()) {
      Domain::OpaqueTileAttribute oa;
      oa.attributeId = matched->wire_id;
      oa.rawBytes.assign(raw_start, raw_start + raw_len);
      item.addOpaqueAttribute(std::move(oa));
    } else {
      item.setGenericAttribute(matched->generic_key, v);
    }
  };

  const size_t start = p.pos;
  bool ok = false;
  switch (matched->format) {
  case CustomAttrWireFormat::U8: {
    uint8_t v = 0;
    if ((ok = p.readU8(v))) {
      storeOrOpaque(p.data + start, sizeof(uint8_t), static_cast<int64_t>(v));
    }
    break;
  }
  case CustomAttrWireFormat::U16: {
    uint16_t v = 0;
    if ((ok = p.readU16(v))) {
      storeOrOpaque(p.data + start, sizeof(uint16_t), static_cast<int64_t>(v));
    }
    break;
  }
  case CustomAttrWireFormat::U32: {
    uint32_t v = 0;
    if ((ok = p.readU32(v))) {
      storeOrOpaque(p.data + start, sizeof(uint32_t), static_cast<int64_t>(v));
    }
    break;
  }
  case CustomAttrWireFormat::StringU16: {
    std::string s;
    if ((ok = p.readString(s))) {
      storeOrOpaque(p.data + start, p.pos - start, std::move(s));
    }
    break;
  }
  }

  if (!ok) {
    OtbmFastDetail::appendOtbmWarning(
        warnings, "Truncated custom item attribute " + std::to_string(attr) +
                      " on item " + std::to_string(item.getServerId()));
    return CustomAttrReadStatus::Truncated;
  }
  return CustomAttrReadStatus::Consumed;
}

} // namespace MapEditor::IO::OtbmItemAttrCodec
