#include "Services/LightingPolicy.h"

#include "Core/Config.h"
#include <algorithm>

namespace MapEditor::Services {

EffectiveAmbient computeEffectiveAmbient(
    int camera_z,
    Domain::WorldLight server_light,
    int client_ambient_percent) noexcept {
    Domain::WorldLight amb = (camera_z > Config::Map::GROUND_LAYER)
                                 ? Domain::WorldLight{0, 215}
                                 : server_light;
    const int clamped_percent = std::clamp(client_ambient_percent, 0, 100);
    const auto min_level = static_cast<uint8_t>((clamped_percent * 255) / 100);
    amb.intensity = std::max(min_level, amb.intensity);
    return EffectiveAmbient{
        amb.intensity,
        amb.color,
        amb.intensity < 250
    };
}

Domain::WorldLight computeEffectivePlayerLight(
    int player_z,
    Domain::WorldLight server_light,
    const Domain::PlayerLightConfig& cfg) noexcept {
    Domain::WorldLight light = Domain::playerLightForConfig(cfg);
    if (light.intensity == 0 &&
        (server_light.intensity < 64 || player_z > Config::Map::GROUND_LAYER)) {
        return Domain::WorldLight{2, 215};
    }
    if (light.intensity > 0 && (light.color == 0 || light.color > 215)) {
        light.color = 215;
    }
    return light;
}

} // namespace MapEditor::Services
