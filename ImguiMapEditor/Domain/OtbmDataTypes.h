#pragma once
#include <cstdint>

namespace MapEditor {
namespace Domain {

enum class OtbmWriteTarget : uint8_t { Otbm = 0, Xml = 1, Both = 2 };

} // namespace Domain
} // namespace MapEditor
