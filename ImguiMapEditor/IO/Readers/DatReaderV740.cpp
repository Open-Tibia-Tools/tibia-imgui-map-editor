#include "DatReaderV740.h"
#include "../Flags/CanonicalFlags.h"

namespace MapEditor {
namespace IO {

uint8_t DatReaderV740::transformFlag(uint8_t raw) {
    return CanonicalFlags::FLAG_TABLE_GEN2[raw];
}

bool DatReaderV740::handleSpecificFlag(uint8_t flag, ClientItem& item, BinaryReader& /*reader*/) {
    if (flag == CanonicalFlags::HAS_OFFSET) {
        item.has_offset = true;
        // V7.40-7.54: Fixed offset, NOT read from file
        item.offset_x = 8;
        item.offset_y = 8;
        return true;
    }
    return false;
}

} // namespace IO
} // namespace MapEditor
