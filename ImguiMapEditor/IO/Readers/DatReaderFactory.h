#pragma once
#include "DatReaderBase.h"
#include "DatReaderV710.h"
#include "DatReaderV740.h"
#include "DatReaderV755.h"
#include "DatReaderV780.h"
#include "DatReaderV860.h"
#include "DatReaderV1010.h"
#include <memory>
#include <stdexcept>

namespace MapEditor {
namespace IO {

/**
 * Factory for creating the appropriate DAT reader based on client version or DAT generation.
 */
class DatReaderFactory {
public:
    static std::unique_ptr<DatReaderBase> create(uint32_t version) {
        if (version >= 710 && version < 740) {
            return std::make_unique<DatReaderV710>();
        }
        if (version >= 740 && version < 755) {
            return std::make_unique<DatReaderV740>();
        }
        if (version >= 755 && version < 780) {
            return std::make_unique<DatReaderV755>();
        }
        if (version >= 780 && version < 855) {
            return std::make_unique<DatReaderV780>();
        }
        if (version >= 855 && version < 1000) {
            return std::make_unique<DatReaderV860>(version);
        }
        if (version == 1000 || version >= 1010) {
            return std::make_unique<DatReaderV1010>(version);
        }

        throw std::runtime_error("Unsupported client version: " + std::to_string(version));
    }

    static std::unique_ptr<DatReaderBase> createForGeneration(uint8_t generation, uint32_t version = 0) {
        switch (generation) {
            case 1: return std::make_unique<DatReaderV710>();
            case 2: return std::make_unique<DatReaderV740>();
            case 3: return std::make_unique<DatReaderV755>();
            case 4: return std::make_unique<DatReaderV780>();
            case 5: return std::make_unique<DatReaderV860>(version != 0 ? version : 860u);
            case 6: return std::make_unique<DatReaderV1010>(version != 0 ? version : 1057u);
            default:
                throw std::runtime_error("Unsupported DAT generation: " + std::to_string(generation));
        }
    }

    static DatResult read(const std::filesystem::path& path,
                          uint32_t version,
                          uint32_t expected_signature = 0) {
        auto reader = create(version);
        return reader->read(path, expected_signature);
    }
};

} // namespace IO
} // namespace MapEditor
