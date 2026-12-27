#pragma once
#include "../BinaryReader.h"
#include "IO/Loader/SourceFragments.h"
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace MapEditor {
namespace IO {

/**
 * Result of DAT parsing
 */
struct DatResult {
    bool success = false;
    uint32_t signature = 0;
    uint32_t max_item_id = 0;
    uint32_t max_outfit_id = 0;
    uint32_t max_effect_id = 0;
    uint32_t max_missile_id = 0;

    std::vector<ClientItem> items;
    std::vector<ClientItem> outfits;
    std::vector<ClientItem> effects;
    std::vector<ClientItem> missiles;

    std::string error;
};

/**
 * Abstract base class for version-specific DAT readers
 */
class DatReaderBase {
public:
    virtual ~DatReaderBase() = default;

    /**
     * Read DAT file.
     * When strict_unknown_flags is true (or setStrictUnknownFlags(true) was called),
     * encountering an unknown/unmapped DAT flag byte aborts parsing with an error
     * instead of risking silent stream desynchronization.
     */
    DatResult read(const std::filesystem::path& path,
                   uint32_t expected_signature = 0,
                   bool strict_unknown_flags = false);

    /**
     * Enable or disable strict abort on unknown DAT flag bytes.
     */
    void setStrictUnknownFlags(bool strict) noexcept {
        strict_unknown_flags_ = strict;
    }

    [[nodiscard]] bool isStrictUnknownFlags() const noexcept {
        return strict_unknown_flags_;
    }

    /**
     * Optional feature overrides (used when ClientVersion specifies explicit format flags).
     */
    void setFeatureOverrides(std::optional<bool> extended,
                             std::optional<bool> frame_durations,
                             std::optional<bool> frame_groups) noexcept {
        override_extended_ = extended;
        override_frame_durations_ = frame_durations;
        override_frame_groups_ = frame_groups;
    }

    /**
     * Get version range this reader supports
     */
    virtual std::pair<uint32_t, uint32_t> getVersionRange() const = 0;

    /**
     * Get reader name for debugging
     */
    virtual const char* getName() const = 0;

    /**
     * Whether this version uses extended (32-bit) sprite IDs
     */
    virtual bool usesExtendedSprites() const { return false; }

    /**
     * Whether this version has frame duration data
     */
    virtual bool hasFrameDurations() const { return false; }

    /**
     * Whether this version uses frame groups (10.57+ for outfits)
     */
    virtual bool hasFrameGroups() const { return false; }

protected:
    virtual void readItemFlags(ClientItem& item, BinaryReader& reader);

    virtual uint8_t transformFlag(uint8_t raw) { return raw; }

    virtual bool handleSpecificFlag(uint8_t flag, ClientItem& item, BinaryReader& reader) {
        (void)flag;
        (void)item;
        (void)reader;
        return false;
    }

    virtual bool shouldReadPatternZ() const { return true; }

    [[nodiscard]] bool effectiveUsesExtendedSprites() const {
        return override_extended_.value_or(usesExtendedSprites());
    }

    [[nodiscard]] bool effectiveHasFrameDurations() const {
        return override_frame_durations_.value_or(hasFrameDurations());
    }

    [[nodiscard]] bool effectiveHasFrameGroups() const {
        return override_frame_groups_.value_or(hasFrameGroups());
    }

private:
    void readCategory(BinaryReader& reader, std::vector<ClientItem>& items,
                      DatCategory category, uint32_t min_id, uint32_t max_id);
    void readSpriteData(ClientItem& item, BinaryReader& reader);

    std::optional<bool> override_extended_;
    std::optional<bool> override_frame_durations_;
    std::optional<bool> override_frame_groups_;
    bool strict_unknown_flags_ = false;
};

} // namespace IO
} // namespace MapEditor
