#include "OtbmItemAttrCodec.h"
#include "Domain/Item.h"
#include "IO/NodeFileWriter.h"
#include <array>
#include <bit>
#include <cstdint>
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

NextItemAttrStatus
nextItemAttrSlice(FastPayload &p,
                  std::span<const CustomItemAttrRule> custom_attrs,
                  ParsedItemAttrSlice &out) noexcept {
  if (p.remaining() == 0u) {
    return NextItemAttrStatus::End;
  }

  uint8_t tag = 0;
  (void)p.readU8(tag);
  out = ParsedItemAttrSlice{};
  out.tag = tag;

  auto readFixed = [&](size_t n) noexcept -> NextItemAttrStatus {
    if (n > p.remaining()) {
      p.pos = p.size;
      return NextItemAttrStatus::Truncated;
    }
    out.payload = std::span<const uint8_t>(p.data + p.pos, n);
    p.pos += n;
    return NextItemAttrStatus::Ok;
  };

  auto readU16String = [&]() noexcept -> NextItemAttrStatus {
    const size_t start = p.pos;
    uint16_t len = 0;
    if (!p.readU16(len) || len > p.remaining()) {
      p.pos = p.size;
      return NextItemAttrStatus::Truncated;
    }
    p.pos += len;
    out.payload = std::span<const uint8_t>(p.data + start, p.pos - start);
    return NextItemAttrStatus::Ok;
  };

  for (const auto &rule : custom_attrs) {
    if (rule.wire_id != tag) {
      continue;
    }
    out.kind = ItemAttrWireKind::CustomNative;
    out.mask = Domain::ItemAttrMask::None;
    switch (rule.format) {
    case CustomAttrWireFormat::U8:
      return readFixed(sizeof(uint8_t));
    case CustomAttrWireFormat::U16:
      return readFixed(sizeof(uint16_t));
    case CustomAttrWireFormat::U32:
      return readFixed(sizeof(uint32_t));
    case CustomAttrWireFormat::StringU16:
      return readU16String();
    }
    return NextItemAttrStatus::Truncated;
  }

  out.kind = ItemAttrWireKind::KnownStandard;
  switch (static_cast<OtbmAttribute>(tag)) {
  case OtbmAttribute::ActionId:
    out.mask = Domain::ItemAttrMask::ActionId;
    return readFixed(2u);
  case OtbmAttribute::UniqueId:
    out.mask = Domain::ItemAttrMask::UniqueId;
    return readFixed(2u);
  case OtbmAttribute::Text:
    out.mask = Domain::ItemAttrMask::Text;
    return readU16String();
  case OtbmAttribute::Desc:
    out.mask = Domain::ItemAttrMask::Desc;
    return readU16String();
  case OtbmAttribute::TeleportDest:
    out.mask = Domain::ItemAttrMask::TeleportDest;
    return readFixed(5u);
  case OtbmAttribute::DepotId:
    out.mask = Domain::ItemAttrMask::DepotId;
    return readFixed(2u);
  case OtbmAttribute::RuneCharges:
    out.mask = Domain::ItemAttrMask::RuneCharges;
    return readFixed(1u);
  case OtbmAttribute::HouseDoorId:
    out.mask = Domain::ItemAttrMask::HouseDoorId;
    return readFixed(1u);
  case OtbmAttribute::Count:
    out.mask = Domain::ItemAttrMask::Count;
    return readFixed(1u);
  case OtbmAttribute::Duration:
    out.mask = Domain::ItemAttrMask::Duration;
    return readFixed(4u);
  case OtbmAttribute::DecayingState:
    out.mask = Domain::ItemAttrMask::RuntimeState17_21;
    return readFixed(1u);
  case OtbmAttribute::WrittenDate:
  case OtbmAttribute::SleeperGuid:
  case OtbmAttribute::SleepStart:
    out.mask = Domain::ItemAttrMask::RuntimeState17_21;
    return readFixed(4u);
  case OtbmAttribute::WrittenBy:
    out.mask = Domain::ItemAttrMask::RuntimeState17_21;
    return readU16String();
  case OtbmAttribute::Charges:
    out.mask = Domain::ItemAttrMask::Charges;
    return readFixed(2u);
  case OtbmAttribute::PodiumOutfit:
    out.mask = Domain::ItemAttrMask::PodiumOutfit;
    return readFixed(15u);
  case OtbmAttribute::Tier:
    out.mask = Domain::ItemAttrMask::Tier;
    return readFixed(1u);
  default:
    out.kind = ItemAttrWireKind::UnknownRest;
    out.mask = Domain::ItemAttrMask::OpaqueUnknown;
    out.payload = std::span<const uint8_t>(p.data + p.pos, p.remaining());
    p.pos = p.size;
    return NextItemAttrStatus::Ok;
  }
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
  auto appendSpan = [&](std::span<const uint8_t> bytes) {
    result.filtered_bytes.insert(result.filtered_bytes.end(), bytes.begin(),
                                 bytes.end());
  };
  auto appendU8 = [&](uint8_t v) { result.filtered_bytes.push_back(v); };
  auto appendU16 = [&](uint16_t v) {
    const auto bytes = std::bit_cast<std::array<uint8_t, 2>>(v);
    appendSpan(bytes);
  };
  auto allows = [&](Domain::ItemAttrMask mask) noexcept -> bool {
    return !filter_by_rules || options.target_rules->allowsItemAttr(mask);
  };

  const std::span<const CustomItemAttrRule> custom_attrs =
      filter_by_rules ? options.target_rules->custom_native_attrs
                      : std::span<const CustomItemAttrRule>{};

  FastPayload p{raw_attrs.data(), raw_attrs.size(), 0u};
  ParsedItemAttrSlice slice;
  while (true) {
    const NextItemAttrStatus status = nextItemAttrSlice(p, custom_attrs, slice);
    if (status == NextItemAttrStatus::End) {
      break;
    }
    if (status == NextItemAttrStatus::Truncated) {
      result.ok = false;
      result.error =
          "Truncated OTBM item attribute " + std::to_string(slice.tag);
      return result;
    }

    if (slice.kind == ItemAttrWireKind::CustomNative) {
      appendU8(slice.tag);
      appendSpan(slice.payload);
      continue;
    }

    if (slice.kind == ItemAttrWireKind::KnownStandard) {
      const auto attr = static_cast<OtbmAttribute>(slice.tag);
      if (attr == OtbmAttribute::RuneCharges) {
        const uint8_t val = slice.payload[0];
        if (allows(Domain::ItemAttrMask::RuneCharges)) {
          appendU8(slice.tag);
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
        continue;
      }

      if (attr == OtbmAttribute::Count) {
        uint8_t val = slice.payload[0];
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
          appendU8(slice.tag);
          appendU8(val);
        } else {
          ++result.stripped_attrs;
        }
        continue;
      }
    }

    if (allows(slice.mask)) {
      appendU8(slice.tag);
      appendSpan(slice.payload);
    } else {
      ++result.stripped_attrs;
    }
  }
  return result;
}

} // namespace MapEditor::IO::OtbmItemAttrCodec
