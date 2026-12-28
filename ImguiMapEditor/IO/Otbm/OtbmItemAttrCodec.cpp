#include "OtbmItemAttrCodec.h"
#include "Domain/Item.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmFastOpaqueParser.h"
#include <cstdint>
#include <cstring>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>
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
  if (!item.hasOpaqueAttributes()) {
    return;
  }
  for (const auto &rule : ctx.rules.custom_native_attrs) {
    for (const auto &oa : item.getOpaqueAttributes()) {
      if (oa.attributeId == rule.wire_id) {
        writer.writeU8(oa.attributeId);
        if (!oa.rawBytes.empty()) {
          writer.writeRAW(oa.rawBytes.data(), oa.rawBytes.size());
        }
        emitted_opaque_wire_ids.push_back(rule.wire_id);
      }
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

  auto storeOpaque = [&](const uint8_t *raw_start, size_t raw_len) {
    Domain::OpaqueTileAttribute oa;
    oa.attributeId = matched->wire_id;
    oa.rawBytes.assign(raw_start, raw_start + raw_len);
    item.addOpaqueAttribute(std::move(oa));
  };

  const size_t start = p.pos;
  bool ok = false;
  switch (matched->format) {
  case CustomAttrWireFormat::U8: {
    uint8_t v = 0;
    if ((ok = p.readU8(v))) {
      storeOpaque(p.data + start, sizeof(uint8_t));
    }
    break;
  }
  case CustomAttrWireFormat::U16: {
    uint16_t v = 0;
    if ((ok = p.readU16(v))) {
      storeOpaque(p.data + start, sizeof(uint16_t));
    }
    break;
  }
  case CustomAttrWireFormat::U32: {
    uint32_t v = 0;
    if ((ok = p.readU32(v))) {
      storeOpaque(p.data + start, sizeof(uint32_t));
    }
    break;
  }
  case CustomAttrWireFormat::StringU16: {
    std::string s;
    if ((ok = p.readString(s))) {
      storeOpaque(p.data + start, p.pos - start);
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

RawItemAttrFilterResult
filterRawItemAttributes(std::span<const uint8_t> raw_attrs,
                        const RawItemAttrFilterOptions &options) {
  RawItemAttrFilterResult result;
  if (raw_attrs.empty()) {
    return result;
  }

  const bool filter_by_rules = (options.target_rules != nullptr);
  const bool remap_fluids =
      options.is_fluid_or_splash && options.source_fluid_mapping.has_value() &&
      options.target_fluid_mapping.has_value() &&
      (*options.source_fluid_mapping != *options.target_fluid_mapping);
  if (!filter_by_rules && !remap_fluids) {
    result.filtered_bytes.assign(raw_attrs.begin(), raw_attrs.end());
    return result;
  }

  result.filtered_bytes.reserve(raw_attrs.size());
  auto appendRaw = [&](const uint8_t *ptr, size_t len) {
    result.filtered_bytes.insert(result.filtered_bytes.end(), ptr, ptr + len);
  };
  auto appendU8 = [&](uint8_t v) { result.filtered_bytes.push_back(v); };
  auto appendU16 = [&](uint16_t v) {
    uint8_t buf[2];
    std::memcpy(buf, &v, 2);
    appendRaw(buf, 2);
  };
  auto allows = [&](Domain::ItemAttrMask mask) noexcept -> bool {
    return !filter_by_rules || options.target_rules->allowsItemAttr(mask);
  };

  size_t off = 0;
  auto readBytes = [&](size_t n) -> const uint8_t * {
    if (n > raw_attrs.size() - off) {
      return nullptr;
    }
    const uint8_t *p = raw_attrs.data() + off;
    off += n;
    return p;
  };
  auto readU16LenString = [&](size_t &total_len) -> const uint8_t * {
    const size_t start = off;
    const uint8_t *len_ptr = readBytes(2);
    if (!len_ptr) {
      return nullptr;
    }
    uint16_t str_len = 0;
    std::memcpy(&str_len, len_ptr, 2);
    if (!readBytes(str_len)) {
      return nullptr;
    }
    total_len = off - start;
    return raw_attrs.data() + start;
  };

  while (off < raw_attrs.size()) {
    const uint8_t raw_tag = raw_attrs[off++];
    const auto attr = static_cast<OtbmAttribute>(raw_tag);

    auto handleFixed = [&](size_t payload_bytes,
                           Domain::ItemAttrMask mask) -> bool {
      const uint8_t *p = readBytes(payload_bytes);
      if (!p) {
        result.ok = false;
        result.error =
            "Truncated OTBM item attribute " + std::to_string(raw_tag);
        return false;
      }
      if (allows(mask)) {
        appendU8(raw_tag);
        appendRaw(p, payload_bytes);
      } else {
        ++result.stripped_attrs;
      }
      return true;
    };

    auto handleString = [&](Domain::ItemAttrMask mask) -> bool {
      size_t total_len = 0;
      const uint8_t *p = readU16LenString(total_len);
      if (!p) {
        result.ok = false;
        result.error =
            "Truncated OTBM string attribute " + std::to_string(raw_tag);
        return false;
      }
      if (allows(mask)) {
        appendU8(raw_tag);
        appendRaw(p, total_len);
      } else {
        ++result.stripped_attrs;
      }
      return true;
    };

    switch (attr) {
    case OtbmAttribute::ActionId:
      if (!handleFixed(2, Domain::ItemAttrMask::ActionId)) return result;
      break;
    case OtbmAttribute::UniqueId:
      if (!handleFixed(2, Domain::ItemAttrMask::UniqueId)) return result;
      break;
    case OtbmAttribute::Text:
      if (!handleString(Domain::ItemAttrMask::Text)) return result;
      break;
    case OtbmAttribute::Desc:
      if (!handleString(Domain::ItemAttrMask::Desc)) return result;
      break;
    case OtbmAttribute::TeleportDest:
      if (!handleFixed(5, Domain::ItemAttrMask::TeleportDest)) return result;
      break;
    case OtbmAttribute::DepotId:
      if (!handleFixed(2, Domain::ItemAttrMask::DepotId)) return result;
      break;
    case OtbmAttribute::RuneCharges: {
      const uint8_t *p = readBytes(1);
      if (!p) {
        result.ok = false;
        result.error = "Truncated OTBM RuneCharges attribute";
        return result;
      }
      const uint8_t val = *p;
      if (allows(Domain::ItemAttrMask::RuneCharges)) {
        appendU8(raw_tag);
        appendU8(val);
      } else if (options.is_stackable && allows(Domain::ItemAttrMask::Count)) {
        appendU8(static_cast<uint8_t>(OtbmAttribute::Count));
        appendU8(val == 0u ? uint8_t{1u} : val);
      } else if (allows(Domain::ItemAttrMask::Charges)) {
        appendU8(static_cast<uint8_t>(OtbmAttribute::Charges));
        appendU16(static_cast<uint16_t>(val));
      } else {
        ++result.stripped_attrs;
      }
      break;
    }
    case OtbmAttribute::HouseDoorId:
      if (!handleFixed(1, Domain::ItemAttrMask::HouseDoorId)) return result;
      break;
    case OtbmAttribute::Count: {
      const uint8_t *p = readBytes(1);
      if (!p) {
        result.ok = false;
        result.error = "Truncated OTBM Count attribute";
        return result;
      }
      uint8_t val = *p;
      if (remap_fluids && val != Domain::LIQUID_NONE) {
        const uint16_t translated = Domain::translateFluidId(
            val, *options.source_fluid_mapping, *options.target_fluid_mapping);
        if (translated != val) {
          ++result.remapped_fluids;
          if (translated == Domain::LIQUID_NONE) {
            ++result.dropped_unmapped_fluids;
          }
          val = static_cast<uint8_t>(translated);
        }
      }
      if (allows(Domain::ItemAttrMask::Count)) {
        appendU8(raw_tag);
        appendU8(val);
      } else {
        ++result.stripped_attrs;
      }
      break;
    }
    case OtbmAttribute::Duration:
      if (!handleFixed(4, Domain::ItemAttrMask::Duration)) return result;
      break;
    case OtbmAttribute::DecayingState:
      if (!handleFixed(1, Domain::ItemAttrMask::RuntimeState17_21)) return result;
      break;
    case OtbmAttribute::WrittenDate:
      if (!handleFixed(4, Domain::ItemAttrMask::RuntimeState17_21)) return result;
      break;
    case OtbmAttribute::WrittenBy:
      if (!handleString(Domain::ItemAttrMask::RuntimeState17_21)) return result;
      break;
    case OtbmAttribute::SleeperGuid:
    case OtbmAttribute::SleepStart:
      if (!handleFixed(4, Domain::ItemAttrMask::RuntimeState17_21)) return result;
      break;
    case OtbmAttribute::Charges:
      if (!handleFixed(2, Domain::ItemAttrMask::Charges)) return result;
      break;
    case OtbmAttribute::PodiumOutfit:
      if (!handleFixed(15, Domain::ItemAttrMask::PodiumOutfit)) return result;
      break;
    case OtbmAttribute::Tier:
      if (!handleFixed(1, Domain::ItemAttrMask::Tier)) return result;
      break;
    default: {
      if (allows(Domain::ItemAttrMask::OpaqueUnknown)) {
        appendU8(raw_tag);
        if (off < raw_attrs.size()) {
          appendRaw(raw_attrs.data() + off, raw_attrs.size() - off);
        }
      } else {
        ++result.stripped_attrs;
      }
      off = raw_attrs.size();
      break;
    }
    }
  }
  return result;
}

} // namespace MapEditor::IO::OtbmItemAttrCodec
