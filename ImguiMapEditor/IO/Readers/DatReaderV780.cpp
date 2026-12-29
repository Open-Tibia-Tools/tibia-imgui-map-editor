#include "DatReaderV780.h"
#include "IO/Flags/CanonicalFlags.h"

namespace MapEditor {
namespace IO {

uint8_t DatReaderV780::transformFlag(uint8_t raw) {
    return CanonicalFlags::FLAG_TABLE_GEN4[raw];
}

} // namespace IO
} // namespace MapEditor
