#pragma once
#include "DatReaderBase.h"
namespace MapEditor {
namespace IO {

/**
 * DAT Reader for Tibia 10.10+ (and 10.00 export format)
 * - Adds: NO_MOVE_ANIMATION, DEFAULT_ACTION, WRAPPABLE, UNWRAPPABLE, TOP_EFFECT, HAS_BONES, USABLE
 * - Uses extended 32-bit sprite IDs (9.60+)
 * - Has frame duration data (10.50+ and 10.00)
 * - Has frame groups for outfits (10.57+ and 10.00)
 */
class DatReaderV1010 : public DatReaderBase {
public:
    explicit DatReaderV1010(uint32_t version = 1010) : version_(version) {}

    std::pair<uint32_t, uint32_t> getVersionRange() const override {
        return {1010, 9999};
    }

    const char* getName() const override {
        return "DatReaderV1010 (Tibia 10.10+)";
    }

protected:
    uint8_t transformFlag(uint8_t raw) override;

    bool shouldReadPatternZ() const override { return true; }
    bool usesExtendedSprites() const override { return version_ >= 960 || version_ == 1000; }
    bool hasFrameDurations() const override { return version_ >= 1050 || version_ == 1000; }
    bool hasFrameGroups() const override { return version_ >= 1057 || version_ == 1000; }

private:
    uint32_t version_;
};

} // namespace IO
} // namespace MapEditor
