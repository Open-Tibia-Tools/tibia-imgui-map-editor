#pragma once

#include <cstdint>
#include <string>

namespace MapEditor::Domain {

struct MountDefinition {
    uint16_t id = 0;
    uint16_t client_id = 0;
    std::string name;
};

} // namespace MapEditor::Domain
