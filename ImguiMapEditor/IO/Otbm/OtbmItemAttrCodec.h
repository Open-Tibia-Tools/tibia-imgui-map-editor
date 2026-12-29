#pragma once

#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "IO/Otbm/OtbmFastReader.h"
#include "IO/Otbm/OtbmWriterInternal.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Domain {
class Item;
} // namespace MapEditor::Domain

namespace MapEditor::IO {

class NodeFileWriteHandle;

struct OtbmStringCheck {
  bool exceeds_wire_u16 = false;
  bool exceeds_server_limit = false;
  bool has_raw_0xfd_to_0xff = false;
};

namespace OtbmItemAttrCodec {

/**
 * Inspect a native u16-length OTBM string against hard u16 wire bounds,
 * server-specific max_string_bytes (strict < 8192 on Canary/Crystal),
 * and raw 0xFD..0xFF bytes when rules.warns_on_non_utf8_0xfd is enabled.
 */
[[nodiscard]] OtbmStringCheck
inspectOtbmString(std::string_view value,
                  const Domain::EffectiveFormatRules &rules) noexcept;

void recordItemStringDiagnostics(const OtbmStringCheck &check, uint32_t item_id,
                                 const char *label, size_t size,
                                 OtbmWriterDetail::ConversionContext &ctx);

// Native OTBM_ATTR_PODIUMOUTFIT (40) codec (TFS >= 1097)
void writePodiumOutfitAttr40(NodeFileWriteHandle &writer,
                             const Domain::Item &item);

bool readPodiumOutfitAttr40(FastPayload &p, Domain::Item &item);

// Data-driven Domain::CustomItemAttrRule writer
void writeCustomNativeAttrs(NodeFileWriteHandle &writer,
                            const Domain::Item &item,
                            OtbmWriterDetail::ConversionContext &ctx,
                            std::vector<uint8_t> &emitted_opaque_wire_ids);

enum class ItemAttrWireKind : uint8_t {
  KnownStandard,
  CustomNative,
  UnknownRest,
};

struct ParsedItemAttrSlice {
  uint8_t tag = 0;
  ItemAttrWireKind kind = ItemAttrWireKind::KnownStandard;
  Domain::ItemAttrMask mask = Domain::ItemAttrMask::OpaqueUnknown;
  std::span<const uint8_t> payload;
};

enum class NextItemAttrStatus : uint8_t {
  End,
  Ok,
  Truncated,
};

/**
 * Shared OTBM item-attribute wire decoder used by both OtbmFastItemParser and
 * filterRawItemAttributes. Checks `custom_attrs` first, then standard OTBM
 * item attributes (ActionId..Tier), and finally captures unknown trailing
 * attributes as UnknownRest. For string attributes, `out.payload` includes the
 * 2-byte little-endian length prefix.
 */
[[nodiscard]] NextItemAttrStatus nextItemAttrSlice(
    FastPayload &p, std::span<const Domain::CustomItemAttrRule> custom_attrs,
    ParsedItemAttrSlice &out) noexcept;

struct RawItemAttrFilterOptions {
  const Domain::EffectiveFormatRules *target_rules = nullptr;
  bool is_fluid_or_splash = false;
  bool is_stackable = false;
  std::optional<Domain::FluidMapping> source_fluid_mapping;
  std::optional<Domain::FluidMapping> target_fluid_mapping;
};

struct RawItemAttrFilterResult {
  bool ok = true;
  std::string error;
  std::vector<uint8_t> filtered_bytes;
  size_t stripped_attrs = 0;
  size_t remapped_fluids = 0;
  size_t dropped_unmapped_fluids = 0;
};

/**
 * Filter a raw OTBM item attribute byte stream against target format rules and
 * optionally translate fluid/splash OTBM_ATTR_COUNT values between dialects.
 */
[[nodiscard]] RawItemAttrFilterResult
filterRawItemAttributes(std::span<const uint8_t> raw_attrs,
                        const RawItemAttrFilterOptions &options);

} // namespace OtbmItemAttrCodec

} // namespace MapEditor::IO
