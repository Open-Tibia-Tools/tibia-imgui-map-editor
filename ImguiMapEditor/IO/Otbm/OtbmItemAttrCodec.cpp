#include "OtbmItemAttrCodec.h"
#include "Domain/Item.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmFastOpaqueParser.h"
#include <climits>
#include <cstdint>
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
using OtbmWriterDetail::ConversionContext;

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
    if (++ctx.server_limit_item_strings == 1) {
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

bool hasCustomAttrRuleForKey(const EffectiveFormatRules &rules,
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

std::optional<int32_t> resolvePreservedInt32(const Item &item,
                                             std::string_view key,
                                             uint32_t typed_val,
                                             int64_t max_native) noexcept {
  if (const auto *attr = item.getGenericAttribute(key)) {
    if (const auto *v = std::get_if<int64_t>(attr)) {
      const bool overflows_native = (*v < 0 || *v > max_native);
      const uint32_t truncated_narrow =
          static_cast<uint32_t>(*v) & static_cast<uint32_t>(max_native);
      if (overflows_native && truncated_narrow == typed_val &&
          *v >= INT32_MIN && *v <= INT32_MAX) {
        return static_cast<int32_t>(*v);
      }
    }
  }
  return typed_val > 0u
             ? std::optional<int32_t>(static_cast<int32_t>(typed_val))
             : std::nullopt;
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
