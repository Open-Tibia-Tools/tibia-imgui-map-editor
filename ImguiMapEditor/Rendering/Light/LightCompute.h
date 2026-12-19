#pragma once

#include "Domain/LightTypes.h"
#include "Rendering/Light/LightCache.h"
#include "Rendering/Light/LightGatherer.h"
#include <cstdint>
#include <vector>

namespace MapEditor::Rendering {

void computeChunkLightSingle(CachedLightGrid &grid,
                             const std::vector<Domain::LightSource> &lights,
                             const Domain::LightConfig &config,
                             int32_t chunk_x, int32_t chunk_y);

void computeChunkLightLayers(CachedLightGrid &grid,
                             const std::vector<FloorLightLayer> &layers,
                             const Domain::LightConfig &config,
                             int32_t chunk_x, int32_t chunk_y);

} // namespace MapEditor::Rendering
