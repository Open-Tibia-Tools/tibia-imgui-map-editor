#pragma once

#include "Domain/FormatRules.h"
#include "IO/Otbm/OtbmFastReader.h"
#include "IO/Otbm/OtbmWriterInternal.h"
#include <cstdint>
#include <string>
#include <vector>

namespace MapEditor::Domain {
class Item;
class ItemDefinitionStore;
} // namespace MapEditor::Domain

namespace MapEditor::IO {

class NodeFileWriteHandle;

namespace OtbmAttributeMapCodec {

// Bidirectional OTBM_ATTR_ATTRIBUTE_MAP (128) & Canary Podium projection
void writeAttributeMapIfNonEmpty(NodeFileWriteHandle &writer,
                                 const Domain::Item &item,
                                 uint32_t effective_server_id,
                                 OtbmWriterDetail::ConversionContext &ctx);

void countOmittedGenericAttrs(const Domain::Item &item,
                              OtbmWriterDetail::ConversionContext &ctx);

bool parseAndSyncAttributeMap(FastPayload &p, Domain::Item &item,
                              const Domain::ItemDefinitionStore *client_data,
                              const Domain::EffectiveFormatRules &rules,
                              std::vector<std::string> &warnings);

} // namespace OtbmAttributeMapCodec

} // namespace MapEditor::IO
