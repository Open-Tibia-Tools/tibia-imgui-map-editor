#pragma once

#include "Domain/ChunkedMap.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/Otbm/OtbmWriterInternal.h"

namespace MapEditor::IO::OtbmWriterDetail {

/**
 * Serializes all non-empty OTBM_TILE_AREA nodes in deterministic
 * (area_x, area_y, area_z) and (world_y, world_x) order, using a bounded
 * sliding-window worker pool when many tile areas exist.
 */
void writeTileAreas(NodeFileWriteHandle &writer, const Domain::ChunkedMap &map,
                    OtbmVersion version, ConversionContext &ctx,
                    OtbmWriteResult &result, const OtbmWriteOptions &options,
                    const OtbmWriteProgressCallback &progress);

} // namespace MapEditor::IO::OtbmWriterDetail
