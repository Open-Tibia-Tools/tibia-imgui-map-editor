#include "DatReaderV860.h"
#include "../Flags/CanonicalFlags.h"

namespace MapEditor {
namespace IO {

uint8_t DatReaderV860::transformFlag(uint8_t raw) {
    return CanonicalFlags::FLAG_TABLE_GEN5[raw];
}

} // namespace IO
} // namespace MapEditor
