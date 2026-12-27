#include "OtbmAttributeMapCodec.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmFastOpaqueParser.h"
#include "IO/Otbm/OtbmItemAttrCodec.h"
#include <algorithm>
#include <array>
#include <bit>
#include <climits>
#include <cstdint>
#include <limits>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

namespace MapEditor::IO::OtbmAttributeMapCodec {
namespace {

using Domain::EffectiveFormatRules;
using Domain::Item;
using Domain::PodiumData;
using Domain::PodiumWireEncoding;
using OtbmItemAttrCodec::hasCustomAttrRuleForKey;
using OtbmItemAttrCodec::inspectOtbmString;
using OtbmItemAttrCodec::recordItemStringDiagnostics;
using OtbmItemAttrCodec::resolvePreservedInt32;
using OtbmWriterDetail::ConversionContext;

// Standard OTBM AttributeMap (128) wire types (RME Redux / TFS / Canary)
enum class WireAttrType : uint8_t {
  String = 1,
  Integer = 2,
  Float = 3,
  Boolean = 4,
  Double = 5,
};

using AttrMapWireValue =
    std::variant<std::string, int32_t, float, bool, double>;

struct AttrMapEntry {
  std::string key;
  AttrMapWireValue value;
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

void appendPodiumAttributeMapEntries(std::vector<AttrMapEntry> &entries,
                                     const PodiumData &podium) {
  auto pushInt = [&entries](const char *key, int32_t v) {
    entries.push_back(AttrMapEntry{key, v});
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

  if (effective_server_id > 0xFFFFu) {
    entries.push_back(
        AttrMapEntry{"serverId", std::bit_cast<int32_t>(effective_server_id)});
  }

  // Only overflowed aid/uid/charges go into AttributeMap (normal values emit natively).
  auto appendOverflow = [&](const char *key, uint32_t typed_val) {
    if (const auto v = resolvePreservedInt32(item, key, typed_val, 0xFFFF);
        v && (*v < 0 || *v > 0xFFFF)) {
      entries.push_back(AttrMapEntry{key, *v});
    }
  };
  appendOverflow("aid", item.getActionId());
  appendOverflow("uid", item.getUniqueId());
  appendOverflow("charges", item.getCharges());

  if (rules.encode_desc_in_attribute_map && !item.getDescription().empty()) {
    entries.push_back(AttrMapEntry{"desc", item.getDescription()});
  }
  if (const auto tier =
          resolvePreservedInt32(item, "tier", item.getTier(), 0xFF);
      tier && *tier != 0 &&
      (rules.encode_tier_in_attribute_map || *tier < 0 || *tier > 0xFF)) {
    entries.push_back(AttrMapEntry{"tier", *tier});
  }

  const bool project_podium =
      rules.podium_encoding == PodiumWireEncoding::CanaryAttributeMap128 &&
      item.hasPodiumOutfit() && item.getPodiumData() != nullptr;
  if (project_podium) {
    appendPodiumAttributeMapEntries(entries, *item.getPodiumData());
  }

  for (const auto &[key, val] : item.getGenericAttributes()) {
    if (key.size() > 0xFFFFu) {
      const OtbmStringCheck key_check = inspectOtbmString(key, rules);
      recordItemStringDiagnostics(key_check, item.getServerId(),
                                  "AttributeMap key", key.size(), ctx);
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
      entries.push_back(AttrMapEntry{key, *s});
    } else if (const auto *iv = std::get_if<int64_t>(&val)) {
      if (*iv < INT32_MIN || *iv > INT32_MAX) {
        if (++ctx.invalid_generic_attrs == 1) {
          spdlog::warn(
              "Generic attribute '{}' value {} out of INT32 range, skipping",
              key, *iv);
        }
        continue;
      }
      entries.push_back(AttrMapEntry{key, static_cast<int32_t>(*iv)});
    } else if (const auto *fv = std::get_if<float>(&val)) {
      entries.push_back(AttrMapEntry{key, *fv});
    } else if (const auto *bv = std::get_if<bool>(&val)) {
      entries.push_back(AttrMapEntry{key, *bv});
    } else if (const auto *dv = std::get_if<double>(&val)) {
      entries.push_back(AttrMapEntry{key, *dv});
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
      if (!p.readLongString(val)) return false;
      item.setGenericAttribute(key, val);
      break;
    }
    case WireAttrType::Integer: {
      uint32_t val = 0;
      if (!p.readU32(val)) return false;
      item.setGenericAttribute(key, static_cast<int64_t>(std::bit_cast<int32_t>(val)));
      break;
    }
    case WireAttrType::Float: {
      uint32_t val = 0;
      if (!p.readU32(val)) return false;
      item.setGenericAttribute(key, std::bit_cast<float>(val));
      break;
    }
    case WireAttrType::Boolean: {
      uint8_t val = 0;
      if (!p.readU8(val)) return false;
      item.setGenericAttribute(key, val != 0);
      break;
    }
    case WireAttrType::Double: {
      uint64_t val = 0;
      if (!p.readU64(val)) return false;
      item.setGenericAttribute(key, std::bit_cast<double>(val));
      break;
    }
    default:
      return false;
    }
  }
  return true;
}

void projectCanaryPodiumFromAttributeMap(Item &item,
                                         const EffectiveFormatRules &rules) {
  const bool has_podium = std::any_of(
      kCanaryPodiumKeys.begin(), kCanaryPodiumKeys.end(),
      [&item](std::string_view key) { return item.hasGenericAttribute(key); });
  if (!has_podium) {
    return;
  }

  PodiumData podium{};
  podium.direction =
      (rules.podium_encoding == PodiumWireEncoding::CanaryAttributeMap128)
          ? rules.default_podium_direction
          : uint8_t{2};
  podium.show_platform = true;

  auto readInt = [&](std::string_view key) -> std::optional<int64_t> {
    if (const auto *attr = item.getGenericAttribute(key)) {
      if (const auto *iv = std::get_if<int64_t>(attr)) return *iv;
      if (const auto *bv = std::get_if<bool>(attr)) return *bv ? 1 : 0;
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
    const OtbmStringCheck key_check = inspectOtbmString(entry.key, ctx.rules);
    recordItemStringDiagnostics(key_check, item.getServerId(),
                                "AttributeMap key", entry.key.size(), ctx);
    writer.writeString(entry.key);

    std::visit(
        [&](const auto &val) {
          using T = std::decay_t<decltype(val)>;
          if constexpr (std::is_same_v<T, std::string>) {
            OtbmStringCheck str_check = inspectOtbmString(val, ctx.rules);
            str_check.exceeds_wire_u16 = false; // u32 writeLongString
            const char *label = (entry.key == "desc")
                                    ? "AttributeMap description"
                                    : "AttributeMap string";
            recordItemStringDiagnostics(str_check, item.getServerId(), label,
                                        val.size(), ctx);
            writer.writeU8(static_cast<uint8_t>(WireAttrType::String));
            writer.writeLongString(val);
          } else if constexpr (std::is_same_v<T, int32_t>) {
            writer.writeU8(static_cast<uint8_t>(WireAttrType::Integer));
            writer.writeU32(std::bit_cast<uint32_t>(val));
          } else if constexpr (std::is_same_v<T, float>) {
            writer.writeU8(static_cast<uint8_t>(WireAttrType::Float));
            writer.writeU32(std::bit_cast<uint32_t>(val));
          } else if constexpr (std::is_same_v<T, bool>) {
            writer.writeU8(static_cast<uint8_t>(WireAttrType::Boolean));
            writer.writeU8(val ? uint8_t{1} : uint8_t{0});
          } else if constexpr (std::is_same_v<T, double>) {
            writer.writeU8(static_cast<uint8_t>(WireAttrType::Double));
            writer.writeU64(std::bit_cast<uint64_t>(val));
          }
        },
        entry.value);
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
          // Sync narrow typed field to low bits so unmodified 2nd saves preserve
          // the overflowed int32 while explicit reset to 0 drops stale values.
          setter(static_cast<int64_t>(static_cast<uint32_t>(*val) &
                                      static_cast<uint32_t>(max_val)));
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

  projectCanaryPodiumFromAttributeMap(item, rules);
  return true;
}

} // namespace MapEditor::IO::OtbmAttributeMapCodec
