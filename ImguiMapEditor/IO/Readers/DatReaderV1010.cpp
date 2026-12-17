#include "DatReaderV1010.h"
#include "../Flags/CanonicalFlags.h"

namespace MapEditor {
namespace IO {

uint8_t DatReaderV1010::transformFlag(uint8_t raw) {
    return CanonicalFlags::FLAG_TABLE_GEN6[raw];
}

} // namespace IO
} // namespace MapEditor
