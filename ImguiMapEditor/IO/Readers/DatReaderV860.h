#pragma once
#include "DatReaderBase.h"
namespace MapEditor {
namespace IO {

/**
 * DAT Reader for Tibia 8.55/8.60 - 9.86
 * - Adds: TRANSLUCENT, CLOTH, MARKET_ITEM
 * - 9.60+ uses extended (32-bit) sprite IDs
 */
class DatReaderV860 : public DatReaderBase {
public:
    explicit DatReaderV860(uint32_t version = 860) : version_(version) {}

    std::pair<uint32_t, uint32_t> getVersionRange() const override {
        return {860, 986};
    }

    const char* getName() const override {
        return "DatReaderV860 (Tibia 8.60-9.86)";
    }

protected:
    uint8_t transformFlag(uint8_t raw) override;

    bool shouldReadPatternZ() const override { return true; }
    bool usesExtendedSprites() const override { return version_ >= 960; }

private:
    uint32_t version_;
};

} // namespace IO
} // namespace MapEditor
