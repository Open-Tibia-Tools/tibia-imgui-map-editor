#pragma once

#include "Domain/Replace/ReplaceTypes.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
}

namespace MapEditor::Domain {
class ItemDefinitionStore;
}

namespace MapEditor::Services::Replace {

class SemanticFlagTable;

inline constexpr size_t kMaxSmartNameTokens = 6u;

/**
 * Compact per-item metadata entry precomputed from `Domain::ItemDefinitionStore`
 * and `SemanticFlagTable` for zero-allocation OKLab Hybrid smart ranking.
 */
struct SmartMetaEntry {
    uint32_t structural_bits = 0u;
    uint16_t slot_position = 0u;
    uint16_t volume = 0u;
    uint16_t ground_speed = 0u;
    int16_t attack = 0;
    int16_t defense = 0;
    int16_t armor = 0;
    uint32_t charges = 0u;
    uint32_t decay_duration = 0u;
    uint8_t shoot_range = 0u;
    uint8_t group = 0u;
    uint8_t item_type = 0u;
    uint8_t weapon_type = 0u;
    uint8_t tile_width = 1u;
    uint8_t tile_height = 1u;
    uint8_t name_token_count = 0u;
    bool valid = false;

    std::array<uint32_t, kMaxSmartNameTokens> name_tokens{};
};

/**
 * Lightweight in-memory lookup table mapping `server_id -> SmartMetaEntry`,
 * keyed by `(catalog_epoch, brush_epoch)` alongside `SemanticFlagTable`.
 */
class SmartMetaTable {
public:
    SmartMetaTable() = default;

    void clear() noexcept;

    void ensureBuilt(const Domain::ItemDefinitionStore* item_store,
                     const SemanticFlagTable& semantic_flags,
                     const Brushes::BrushRegistry* brush_registry,
                     uint64_t catalog_epoch,
                     uint64_t brush_epoch);

    [[nodiscard]] const SmartMetaEntry* find(uint16_t server_id) const noexcept {
        if (server_id >= entries_.size()) {
            return nullptr;
        }
        const SmartMetaEntry& entry = entries_[server_id];
        return entry.valid ? &entry : nullptr;
    }

    [[nodiscard]] bool matchesEpoch(uint64_t catalog_epoch,
                                    uint64_t brush_epoch) const noexcept {
        return built_ && catalog_epoch_ == catalog_epoch &&
               brush_epoch_ == brush_epoch;
    }

private:
    std::vector<SmartMetaEntry> entries_;
    uint64_t catalog_epoch_ = 0u;
    uint64_t brush_epoch_ = 0u;
    const Domain::ItemDefinitionStore* built_store_ = nullptr;
    const Brushes::BrushRegistry* built_registry_ = nullptr;
    bool built_ = false;
};

/**
 * Sørensen-Dice token overlap in [0.0, 1.0] over pre-hashed lowercase ASCII
 * item name tokens (excluding stop-words and 1-char tokens).
 */
[[nodiscard]] double computeSmartNameSimilarity(
    const SmartMetaEntry& src,
    const SmartMetaEntry& tgt) noexcept;

/**
 * Soft weighted attribute similarity in [0.0, 1.0] across structural/brush/flag
 * identity and conditional gameplay/XML/Proto/OTB attributes, scaled by the
 * sub-group multipliers in `tuning`.
 */
[[nodiscard]] double computeSmartAttributeSimilarity(
    const SmartMetaEntry& src,
    const SmartMetaEntry& tgt,
    const Domain::Replace::OklabTuningParams& tuning = {}) noexcept;

} // namespace MapEditor::Services::Replace
