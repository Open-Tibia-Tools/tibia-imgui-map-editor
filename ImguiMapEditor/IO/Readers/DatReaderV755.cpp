#include "DatReaderV755.h"
#include "../Flags/CanonicalFlags.h"

namespace MapEditor {
namespace IO {

uint8_t DatReaderV755::transformFlag(uint8_t raw) {
    return CanonicalFlags::FLAG_TABLE_GEN3[raw];
}

} // namespace IO
} // namespace MapEditor
