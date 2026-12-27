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
class ItemDefinitionStore;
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

/**
 * P1-08: Resolve an AttributeMap-preserved int32 (aid/uid/tier/charges) without
 * losing overflowing values on 2nd+ saves when the narrow typed field is 0.
 */
[[nodiscard]] std::optional<int32_t>
resolvePreservedInt32(const Domain::Item &item, std::string_view key,
                      uint32_t typed_val, int64_t max_native) noexcept;

// Bidirectional OTBM_ATTR_ATTRIBUTE_MAP (128) & Canary Podium projection (P0-04, P0-05)
void writeAttributeMapIfNonEmpty(NodeFileWriteHandle &writer,
                                 const Domain::Item &item,
                                 uint32_t effective_server_id,
                                 OtbmWriterDetail::ConversionContext &ctx);

void countOmittedGenericAttrs(const Domain::Item &item,
                              OtbmWriterDetail::ConversionContext &ctx);

bool parseAndSyncAttributeMap(FastPayload &p, Domain::Item &item,
                              const Domain::ItemDefinitionStore *client_data,
                              const Domain::EffectiveFormatRules &rules,
                              bool explicit_rules,
                              std::vector<std::string> &warnings);

// Native OTBM_ATTR_PODIUMOUTFIT (40) codec (TFS >= 1097)
void writePodiumOutfitAttr40(NodeFileWriteHandle &writer,
                             const Domain::Item &item);

bool readPodiumOutfitAttr40(FastPayload &p, Domain::Item &item);

// Data-driven Domain::CustomItemAttrRule codec (P2-14)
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
