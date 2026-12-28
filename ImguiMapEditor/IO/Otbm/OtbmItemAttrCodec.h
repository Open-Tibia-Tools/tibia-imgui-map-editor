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

// Data-driven Domain::CustomItemAttrRule codec
void writeCustomNativeAttrs(NodeFileWriteHandle &writer,
                            const Domain::Item &item,
                            OtbmWriterDetail::ConversionContext &ctx,
                            std::vector<uint8_t> &emitted_opaque_wire_ids);

enum class CustomAttrReadStatus : uint8_t {
  NotMatched,
  Consumed,
  Truncated,
};

[[nodiscard]] CustomAttrReadStatus
tryReadCustomNativeAttr(FastPayload &p, uint8_t attr, Domain::Item &item,
                        const Domain::EffectiveFormatRules &rules,
                        std::vector<std::string> &warnings);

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
