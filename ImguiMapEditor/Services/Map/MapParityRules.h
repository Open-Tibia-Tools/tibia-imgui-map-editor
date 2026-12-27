#pragma once

#include "Domain/FormatRules.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Position.h"
#include "Services/Map/MapParityTypes.h"
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace MapEditor::Domain {
class Item;
class ItemDefinition;
using ItemType = ItemDefinition;
class ItemDefinitionStore;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services {

/**
 * Pure, stateless parity rule evaluators shared by MapParityValidator,
 * MapFormatChangeAnalyzer, and MapParityFixer (single source of truth for
 * item/string/tile compatibility checks).
 */
namespace MapParityRules {

inline constexpr uint16_t kMaxContainerDepth = 128u;

[[nodiscard]] bool hasRaw0xFdTo0xFf(std::string_view value) noexcept;

[[nodiscard]] const Domain::ItemType *
resolveItemType(const Domain::Item &item,
                const Domain::ItemDefinitionStore *catalog,
                bool catalog_available) noexcept;

[[nodiscard]] bool
hasCustomAttrRuleForKey(const Domain::EffectiveFormatRules &rules,
                        std::string_view key) noexcept;

[[nodiscard]] bool
hasCustomAttrRuleForWireId(const Domain::EffectiveFormatRules &rules,
                           uint8_t wire_id) noexcept;

[[nodiscard]] bool hasPreservedNonZeroTier(const Domain::Item &item) noexcept;

[[nodiscard]] bool hasLossyGenericAttrs(
    const Domain::Item &item,
    const Domain::EffectiveFormatRules &rules) noexcept;

[[nodiscard]] bool hasLossyOpaqueAttrs(
    const Domain::Item &item,
    const Domain::EffectiveFormatRules &rules) noexcept;

[[nodiscard]] bool isItemDescriptionLossy(
    const Domain::Item &item,
    const Domain::MapFormatProfile &profile,
    const Domain::EffectiveFormatRules &rules) noexcept;

void inspectStringConstraints(std::string_view value, std::string_view label,
                              const Domain::EffectiveFormatRules &rules,
                              std::optional<Domain::Position> pos,
                              uint32_t entity_id,
                              std::vector<ParityIssue> &out);

void inspectTileParity(const Domain::Tile &tile, int16_t floor,
                       const Domain::MapFormatProfile &profile,
                       const Domain::EffectiveFormatRules &rules,
                       const Domain::ItemDefinitionStore *catalog,
                       bool catalog_available, std::vector<ParityIssue> &out);

} // namespace MapParityRules
} // namespace MapEditor::Services
