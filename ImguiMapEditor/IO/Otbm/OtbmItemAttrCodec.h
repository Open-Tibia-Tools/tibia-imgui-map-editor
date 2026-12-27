#pragma once

#include "Domain/FormatRules.h"
#include "IO/Otbm/OtbmFastReader.h"
#include "IO/Otbm/OtbmWriterInternal.h"
#include <cstdint>
#include <optional>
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

[[nodiscard]] bool
hasCustomAttrRuleForKey(const Domain::EffectiveFormatRules &rules,
                        std::string_view key) noexcept;

/**
 * Resolve an AttributeMap-preserved int32 (aid/uid/tier/charges) only when the
 * narrow typed field still matches the truncated low bits of the overflowed
 * value, so resetting the typed field to 0 never resurrects a stale overflow.
 */
[[nodiscard]] std::optional<int32_t>
resolvePreservedInt32(const Domain::Item &item, std::string_view key,
                      uint32_t typed_val, int64_t max_native) noexcept;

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

} // namespace OtbmItemAttrCodec

} // namespace MapEditor::IO
