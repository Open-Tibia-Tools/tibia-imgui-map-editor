#pragma once

#include "IO/Protobuf/AppearancesCodec.h"
#include "IO/Readers/DatReaderBase.h"

#include <string>
#include <vector>

namespace MapEditor::IO {

/**
 * Converts a decoded Tibia 12-15 ProtobufAppearancesDocument into IO::DatResult
 * so the rest of the editor (ItemDefinitionResolver, CreatureRenderer, etc.)
 * consumes uniform ClientItem records.
 */
class ProtobufToDatConverter {
public:
    ProtobufToDatConverter() = delete;

    [[nodiscard]] static DatResult convert(const ProtobufAppearancesDocument& doc,
                                           std::vector<std::string>* warnings = nullptr);
};

} // namespace MapEditor::IO
