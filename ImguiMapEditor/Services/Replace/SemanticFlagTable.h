#pragma once

#include "Domain/Replace/ReplaceTypes.h"

#include <cstdint>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
}

namespace MapEditor::Domain {
class ItemDefinitionStore;
}

namespace MapEditor::Services::Replace {

enum class BrushSemanticFlag : uint8_t {
    None = 0u,
    IsWall = 1u << 0u,
    IsBorder = 1u << 1u,
    IsTable = 1u << 2u,
    IsCarpet = 1u << 3u,
    IsBrushDoor = 1u << 4u,
};

[[nodiscard]] constexpr inline BrushSemanticFlag
operator|(BrushSemanticFlag a, BrushSemanticFlag b) noexcept {
    return static_cast<BrushSemanticFlag>(static_cast<uint8_t>(a) |
                                          static_cast<uint8_t>(b));
}

[[nodiscard]] constexpr inline BrushSemanticFlag
operator&(BrushSemanticFlag a, BrushSemanticFlag b) noexcept {
    return static_cast<BrushSemanticFlag>(static_cast<uint8_t>(a) &
                                          static_cast<uint8_t>(b));
}

[[nodiscard]] constexpr inline bool
hasBrushFlag(uint8_t mask, BrushSemanticFlag flag) noexcept {
    return (mask & static_cast<uint8_t>(flag)) != 0u;
}

/**
 * Flat O(1) lookup table mapping `server_id -> BrushSemanticFlag` bitmask
 * derived from `Brushes::BrushRegistry`, keyed by `(catalog_epoch, brush_epoch)`.
 */
class SemanticFlagTable {
public:
    SemanticFlagTable() = default;

    void clear() noexcept;

    void ensureBuilt(const Domain::ItemDefinitionStore* item_store,
                     const Brushes::BrushRegistry* brush_registry,
                     uint64_t catalog_epoch,
                     uint64_t brush_epoch);

    [[nodiscard]] uint8_t getFlags(uint16_t server_id) const noexcept {
        return server_id < flags_.size() ? flags_[server_id] : uint8_t{0u};
    }

    [[nodiscard]] bool hasFlag(uint16_t server_id,
                               BrushSemanticFlag flag) const noexcept {
        return hasBrushFlag(getFlags(server_id), flag);
    }

    [[nodiscard]] bool matchesEpoch(uint64_t catalog_epoch,
                                    uint64_t brush_epoch) const noexcept {
        return built_ && catalog_epoch_ == catalog_epoch &&
               brush_epoch_ == brush_epoch;
    }

private:
    void setFlag(uint16_t server_id, BrushSemanticFlag flag);

    std::vector<uint8_t> flags_;
    uint64_t catalog_epoch_ = 0u;
    uint64_t brush_epoch_ = 0u;
    const Brushes::BrushRegistry* built_registry_ = nullptr;
    bool built_ = false;
};

/**
 * 10-stage Redux parity property filter (`None`, `Similar`, `Exact`) with
 * 16-bit `kSemanticFlags` (`ItemFlag::Corpse`, `isRune()`, `SemanticFlagTable`,
 * `SlotPosition`).
 */
[[nodiscard]] bool matchesSuggestionFilter(
    uint16_t source_id,
    uint16_t target_id,
    Domain::Replace::SuggestionFilterMode mode,
    const Domain::ItemDefinitionStore& item_store,
    const SemanticFlagTable& semantic_flags,
    const Domain::Replace::VisualIndexEntrySnapshot& src_data,
    const Domain::Replace::VisualIndexEntrySnapshot& tgt_data) noexcept;

} // namespace MapEditor::Services::Replace
