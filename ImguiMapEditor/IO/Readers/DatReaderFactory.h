#pragma once
#include "DatReaderBase.h"
#include "DatReaderV710.h"
#include "DatReaderV740.h"
#include "DatReaderV755.h"
#include "DatReaderV780.h"
#include "DatReaderV860.h"
#include "DatReaderV1010.h"
#include "Domain/ClientVersionTypes.h"
#include <memory>
#include <stdexcept>

namespace MapEditor {
namespace IO {

/**
 * Factory for creating the appropriate DAT reader based on client version,
 * Domain::DatFormat, or DAT generation.
 *
 * Uses Domain::datFormatForVersion() as the single source of truth for
 * Version -> DatFormat mapping.
 */
class DatReaderFactory {
public:
    static std::unique_ptr<DatReaderBase> createForFormat(Domain::DatFormat format,
                                                          uint32_t fallback_version = 0) {
        const Domain::DatFormat effective =
            (format != Domain::DatFormat::Unknown)
                ? format
                : Domain::datFormatForVersion(fallback_version);

        switch (effective) {
            case Domain::DatFormat::Format710:
                return std::make_unique<DatReaderV710>();
            case Domain::DatFormat::Format74:
                return std::make_unique<DatReaderV740>();
            case Domain::DatFormat::Format755:
                return std::make_unique<DatReaderV755>();
            case Domain::DatFormat::Format78:
                return std::make_unique<DatReaderV780>();
            case Domain::DatFormat::Format86:
                return std::make_unique<DatReaderV860>(860u);
            case Domain::DatFormat::Format96:
                return std::make_unique<DatReaderV860>(960u);
            case Domain::DatFormat::Format1010:
                return std::make_unique<DatReaderV1010>(1010u);
            case Domain::DatFormat::Format1050:
                return std::make_unique<DatReaderV1010>(1050u);
            case Domain::DatFormat::Format1057:
                return std::make_unique<DatReaderV1010>(1057u);
            case Domain::DatFormat::Unknown:
            default:
                throw std::runtime_error(
                    "Unsupported client version: " + std::to_string(fallback_version));
        }
    }

    static std::unique_ptr<DatReaderBase> create(uint32_t version) {
        return createForFormat(Domain::datFormatForVersion(version), version);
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
