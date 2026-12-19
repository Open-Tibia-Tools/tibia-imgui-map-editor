#pragma once

#include <cstdint>

namespace MapEditor::Domain {

struct WorldLight {
    uint8_t intensity = 250;
    uint8_t color = 215;

    bool operator==(const WorldLight&) const = default;
};

struct PlayerLightConfig {
    enum class Preset : uint8_t {
        Off,
        UtevoLux,
        UtevoGranLux,
        UtevoVisLux,
        Torch,
        Custom
    };

    Preset preset = Preset::Torch;
    uint8_t custom_intensity = 6;
    uint8_t custom_color = 215;

    bool operator==(const PlayerLightConfig&) const = default;
};

[[nodiscard]] constexpr WorldLight playerLightForConfig(const PlayerLightConfig& cfg) noexcept {
    switch (cfg.preset) {
        case PlayerLightConfig::Preset::Off:          return WorldLight{0, 215};
        case PlayerLightConfig::Preset::UtevoLux:     return WorldLight{6, 215};
        case PlayerLightConfig::Preset::UtevoGranLux: return WorldLight{8, 215};
        case PlayerLightConfig::Preset::UtevoVisLux:  return WorldLight{9, 215};
        case PlayerLightConfig::Preset::Torch:        return WorldLight{7, 206};
        case PlayerLightConfig::Preset::Custom:
            return WorldLight{cfg.custom_intensity, cfg.custom_color};
    }
    return WorldLight{0, 215};
}

} // namespace MapEditor::Domain
