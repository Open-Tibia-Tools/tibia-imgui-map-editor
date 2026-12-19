#pragma once

#include "Domain/LightingSettings.h"
#include <cstdint>

namespace MapEditor::Services {

struct EffectiveAmbient {
    uint8_t intensity = 250;
    uint8_t color = 215;
    bool is_dark = false;
};

[[nodiscard]] EffectiveAmbient computeEffectiveAmbient(
    int camera_z,
    Domain::WorldLight server_light,
    int client_ambient_percent) noexcept;

[[nodiscard]] Domain::WorldLight computeEffectivePlayerLight(
    int player_z,
    Domain::WorldLight server_light,
    const Domain::PlayerLightConfig& cfg) noexcept;

} // namespace MapEditor::Services
