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
 * Fine-grained sub-class inside an `ItemArchetype` used for soft intra-class
 * domain affinity refinement and tooltip class labels.
 */
enum class ItemSubClass : uint8_t {
    None = 0,
    Helmet = 1,
    BodyArmor = 2,
    Legs = 3,
    Boots = 4,
    Shield = 5,
    MeleeWeapon = 6,
    RangedWeapon = 7,
    WandRod = 8,
    Jewelry = 9,
    Ammo = 10,
    StaticProp = 11,
    MoveableProp = 12,
    Door = 13,
    FloorChange = 14,
    Food = 15,
    Potion = 16,
    Rune = 17,
    Tool = 18,
    FluidVessel = 19,
    Corpse = 20,
};

/**
 * Compact per-item metadata entry precomputed from `Domain::ItemDefinitionStore`
 * and `SemanticFlagTable` for zero-allocation OKLab Hybrid V2 ranking.
 */
struct SmartMetaEntry {
    uint32_t structural_bits = 0u;
    Domain::Replace::ItemArchetype archetype =
        Domain::Replace::ItemArchetype::WorldProp;
    ItemSubClass sub_class = ItemSubClass::None;
    uint8_t market_category = 0u;
    int8_t always_on_top_order = 0;
    bool is_cloth = false;
    uint16_t slot_position = 0u;
    uint16_t volume = 0u;
    uint16_t ground_speed = 0u;
    int16_t attack = 0;
    int16_t defense = 0;
    int16_t armor = 0;
    uint8_t group = 0u;
    uint8_t item_type = 0u;
    uint8_t weapon_type = 0u;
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
 * item name tokens (excluding stop-words, 1-char tokens, and synthetic
 * `"Item <id>"` fallback names).
 */
[[nodiscard]] double computeSmartNameSimilarity(
    const SmartMetaEntry& src,
    const SmartMetaEntry& tgt) noexcept;

/**
 * Soft multiplicative domain affinity in [0.15, 1.0] computed via the 9x9
 * archetype compatibility matrix, intra-class sub-class refinement
 * (`market_category` / `slot_position` / `weapon_type`), and a single gentle
 * archetype-aware rasterized footprint factor. Smoothly scaled by
 * `affinity_strength` (`0.0 -> 1.00`, `1.0 -> balanced`, `1.5 -> strong`),
 * never performing hard yes/no exclusion.
 */
[[nodiscard]] double computeSoftDomainAffinity(
    const SmartMetaEntry& src,
    const SmartMetaEntry& tgt,
    uint8_t src_tw,
    uint8_t src_th,
    uint8_t tgt_tw,
    uint8_t tgt_th,
    double affinity_strength = 1.0) noexcept;

/**
 * Discrete class tier for Stage-2 `SameClassFirst` re-ranking:
 *   0 = same archetype + matching (or unspecified) sub-class
 *   1 = same archetype (different sub-class) or same macro-universe
 *   2 = cross-domain
 */
[[nodiscard]] uint8_t computeClassTier(
    const SmartMetaEntry& src,
    const SmartMetaEntry& tgt) noexcept;

/**
 * ASCII-safe short label for an `ItemArchetype` (suitable for UI tooltips).
 */
[[nodiscard]] const char* archetypeDisplayName(
    Domain::Replace::ItemArchetype archetype) noexcept;

/**
 * ASCII-safe short label for an item, preferring fine sub-class names
 * (`"Armor"`, `"Helmet"`, `"Weapon"`, `"Shield"`, etc.) when known.
 */
[[nodiscard]] const char* smartMetaDisplayLabel(
    const SmartMetaEntry& meta) noexcept;

} // namespace MapEditor::Services::Replace
