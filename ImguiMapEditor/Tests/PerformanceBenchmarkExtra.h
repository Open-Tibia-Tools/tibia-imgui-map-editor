#pragma once

#include "Domain/Position.h"
#include <filesystem>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
}

namespace Services {
class ClientDataService;
class SpriteManager;
struct ViewSettings;
} // namespace Services

namespace Rendering {
class MapRenderer;
class RenderState;
} // namespace Rendering

void runExtended10PercentBenchmarks(
    Domain::ChunkedMap &map, Services::ClientDataService &client_data,
    Services::SpriteManager &sprite_manager, Rendering::MapRenderer &renderer,
    Rendering::RenderState &state, Services::ViewSettings &settings,
    Domain::Position hotspot, int vw, int vh,
    const std::filesystem::path &golden_dir, bool save_light_golden);

} // namespace MapEditor
