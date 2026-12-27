#include "OtbmSettings.h"
#include "ConfigService.h"

namespace MapEditor {
namespace Services {

void OtbmSettings::loadFromConfig(const ConfigService& config) {
    int read_val = config.get<int>("otbm.waypoint_read", static_cast<int>(Domain::OtbmReadSource::Otbm));
    if (read_val < 0 || read_val > static_cast<int>(Domain::OtbmReadSource::Xml)) {
        read_val = static_cast<int>(Domain::OtbmReadSource::Otbm);
    }
    waypoint_read = static_cast<Domain::OtbmReadSource>(read_val);

    int write_val = config.get<int>("otbm.waypoint_write", static_cast<int>(Domain::OtbmWriteTarget::Otbm));
    if (write_val < 0 || write_val > static_cast<int>(Domain::OtbmWriteTarget::Both)) {
        write_val = static_cast<int>(Domain::OtbmWriteTarget::Otbm);
    }
    waypoint_write = static_cast<Domain::OtbmWriteTarget>(write_val);

    use_otb_magic = config.get<bool>("otbm.use_otb_magic", false);

    int validation_val = config.get<int>(
        "otbm.pre_save_validation",
        static_cast<int>(PreSaveValidationMode::BlockOnErrors));
    if (validation_val < static_cast<int>(PreSaveValidationMode::Off) ||
        validation_val > static_cast<int>(PreSaveValidationMode::BlockOnErrors)) {
        validation_val = static_cast<int>(PreSaveValidationMode::BlockOnErrors);
    }
    pre_save_validation = static_cast<PreSaveValidationMode>(validation_val);
}

void OtbmSettings::saveToConfig(ConfigService& config) const {
    config.set("otbm.waypoint_read", static_cast<int>(waypoint_read));
    config.set("otbm.waypoint_write", static_cast<int>(waypoint_write));
    config.set("otbm.use_otb_magic", use_otb_magic);
    config.set("otbm.pre_save_validation", static_cast<int>(pre_save_validation));
}

} // namespace Services
} // namespace MapEditor
