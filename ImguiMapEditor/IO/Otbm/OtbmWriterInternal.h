#pragma once
#include "IO/Otbm/OtbmWriter.h"
#include "IO/NodeFileWriter.h"

namespace MapEditor::IO::OtbmWriterDetail {

struct ConversionContext {
    OtbmConversionMode mode = OtbmConversionMode::None;
    const Domain::ItemDefinitionStore* client_data = nullptr;
    size_t items_converted = 0;
    size_t items_skipped = 0;
};

bool writeTile(
    NodeFileWriteHandle& writer,
    const Domain::Position& pos,
    const Domain::Tile& tile,
    size_t& items_written,
    OtbmVersion version,
    ConversionContext& ctx
);

} // namespace MapEditor::IO::OtbmWriterDetail
