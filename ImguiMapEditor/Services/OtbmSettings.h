#pragma once
#include "Domain/OtbmDataTypes.h"
#include <cstdint>

namespace MapEditor {
namespace Services {

class ConfigService;

enum class PreSaveValidationMode : uint8_t {
    Off = 0,
    WarnOnly = 1,
    BlockOnErrors = 2,
};

struct OtbmSettings {
    Domain::OtbmReadSource waypoint_read = Domain::OtbmReadSource::Otbm;
    Domain::OtbmWriteTarget waypoint_write = Domain::OtbmWriteTarget::Otbm;
    bool use_otb_magic = false;
    PreSaveValidationMode pre_save_validation = PreSaveValidationMode::BlockOnErrors;

    void loadFromConfig(const ConfigService& config);
    void saveToConfig(ConfigService& config) const;
};

} // namespace Services
} // namespace MapEditor
