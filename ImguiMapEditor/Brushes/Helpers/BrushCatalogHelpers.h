#pragma once

/**
 * @file BrushCatalogHelpers.h
 * @brief ImGui-free brush catalog bucket specs, usability checks, and canonical
 *        sorting shared by AllBrushesModel, ReplaceLibraryPanel, and
 *        MapItemCollector.
 */

#include "Brushes/Core/IBrush.h"

#include <array>
#include <cstdint>
#include <span>

namespace MapEditor::Brushes::Helpers {

enum class BrushCatalogCategory : uint8_t {
  Ground = 0,
  Wall,
  WallDecoration,
  Doodad,
  Table,
  Carpet,
  Borders,
  Doors,
  Monsters,
  Npcs,
  Creatures,
};

struct BrushCatalogBucketSpec {
  BrushCatalogCategory category = BrushCatalogCategory::Ground;
  BrushType type = BrushType::Ground;
  const char *display_name = "";
  bool creature_npc_only = false;
};

/**
 * Canonical "All brushes" XML palette bucket order with unified Creatures
 * (8 buckets: Ground, Wall, Wall Decoration, Doodad, Table, Carpet, Borders,
 * Creatures) for non-Canary/TFS/SRV maps.
 */
inline constexpr std::array<BrushCatalogBucketSpec, 8>
    kXmlCatalogBucketSpecsUnified{{
        {BrushCatalogCategory::Ground, BrushType::Ground, "Ground", false},
        {BrushCatalogCategory::Wall, BrushType::Wall, "Wall", false},
        {BrushCatalogCategory::WallDecoration, BrushType::WallDecoration,
         "Wall Decoration", false},
        {BrushCatalogCategory::Doodad, BrushType::Doodad, "Doodad", false},
        {BrushCatalogCategory::Table, BrushType::Table, "Table", false},
        {BrushCatalogCategory::Carpet, BrushType::Carpet, "Carpet", false},
        {BrushCatalogCategory::Borders, BrushType::Border, "Borders", false},
        {BrushCatalogCategory::Creatures, BrushType::Creature, "Creatures",
         false},
    }};

/**
 * Canonical "All brushes" XML palette bucket order with split Creatures
 * (9 buckets: Ground, Wall, Wall Decoration, Doodad, Table, Carpet, Borders,
 * Monsters, NPCs) for Canary/Crystal split-spawn maps.
 */
inline constexpr std::array<BrushCatalogBucketSpec, 9>
    kXmlCatalogBucketSpecsSplit{{
        {BrushCatalogCategory::Ground, BrushType::Ground, "Ground", false},
        {BrushCatalogCategory::Wall, BrushType::Wall, "Wall", false},
        {BrushCatalogCategory::WallDecoration, BrushType::WallDecoration,
         "Wall Decoration", false},
        {BrushCatalogCategory::Doodad, BrushType::Doodad, "Doodad", false},
        {BrushCatalogCategory::Table, BrushType::Table, "Table", false},
        {BrushCatalogCategory::Carpet, BrushType::Carpet, "Carpet", false},
        {BrushCatalogCategory::Borders, BrushType::Border, "Borders", false},
        {BrushCatalogCategory::Monsters, BrushType::Creature, "Monsters",
         false},
        {BrushCatalogCategory::Npcs, BrushType::Creature, "NPCs", true},
    }};

inline constexpr auto &kXmlCatalogBucketSpecs = kXmlCatalogBucketSpecsUnified;

/**
 * Returns the XML catalog bucket table (`kXmlCatalogBucketSpecsSplit` when
 * `split_creatures` is true, `kXmlCatalogBucketSpecsUnified` otherwise).
 */
[[nodiscard]] std::span<const BrushCatalogBucketSpec>
xmlCatalogBucketSpecs(bool split_creatures = false) noexcept;

/**
 * Canonical Replace Tool brush catalog bucket order (8 buckets: Ground, Wall,
 * Wall Decoration, Doodad, Table, Carpet, Borders, Doors). Excludes Creature
 * (Monsters/NPCs), OptionalBorder (0-item tile-flag tool), and technical tools.
 */
inline constexpr std::array<BrushCatalogBucketSpec, 8>
    kReplaceCatalogBucketSpecs{{
        {BrushCatalogCategory::Ground, BrushType::Ground, "Ground", false},
        {BrushCatalogCategory::Wall, BrushType::Wall, "Wall", false},
        {BrushCatalogCategory::WallDecoration, BrushType::WallDecoration,
         "Wall Decoration", false},
        {BrushCatalogCategory::Doodad, BrushType::Doodad, "Doodad", false},
        {BrushCatalogCategory::Table, BrushType::Table, "Table", false},
        {BrushCatalogCategory::Carpet, BrushType::Carpet, "Carpet", false},
        {BrushCatalogCategory::Borders, BrushType::Border, "Borders", false},
        {BrushCatalogCategory::Doors, BrushType::Door, "Doors", false},
    }};

/**
 * Returns true strictly for XML-loaded map/entity brush types shown in the
 * "All brushes" palette (excludes Door, OptionalBorder, Raw, and technical tools).
 */
[[nodiscard]] bool isXmlCatalogBrushType(BrushType type) noexcept;

/**
 * Returns true for material/replace catalog brush types (Ground, Wall,
 * WallDecoration, Doodad, Table, Carpet, Border; plus Door when
 * `include_doors` is true).
 */
[[nodiscard]] bool isReplaceCatalogBrushType(BrushType type,
                                             bool include_doors = true) noexcept;

/**
 * Returns true iff `brush` is a usable XML-loaded brush (filters out empty
 * forward-declaration stubs with no items, borders, or preview lookId).
 */
[[nodiscard]] bool isUsableXmlBrush(const IBrush *brush) noexcept;

/**
 * Returns true iff `brush` is a usable catalog brush for Replace Library /
 * MapItemCollector (filters out empty stubs; includes DoorBrush when
 * `include_doors` is true).
 */
[[nodiscard]] bool isUsableCatalogBrush(const IBrush *brush,
                                        bool include_doors = false) noexcept;

/**
 * Returns the bucket index in `xmlCatalogBucketSpecs(split_creatures)` (0..7
 * when unified, 0..8 when split), or -1 if `brush` does not belong to any XML
 * catalog bucket.
 */
[[nodiscard]] int xmlCatalogBucketIndex(const IBrush *brush,
                                        bool split_creatures = false) noexcept;

/**
 * Returns the bucket index in `kReplaceCatalogBucketSpecs` (0..7), or -1 if
 * `type` does not belong to any Replace catalog bucket (or is Door when
 * `!include_doors`).
 */
[[nodiscard]] int brushCatalogBucketIndex(BrushType type,
                                          bool include_doors = true) noexcept;

/**
 * Returns the bucket index in `kReplaceCatalogBucketSpecs` (0..7), or -1 if
 * `brush` is null or does not belong to any Replace catalog bucket.
 */
[[nodiscard]] int brushCatalogBucketIndex(const IBrush *brush,
                                          bool include_doors = true) noexcept;

/**
 * Case-insensitive ASCII name comparator (tie-breaks by raw byte order).
 */
[[nodiscard]] bool compareBrushNamesAsc(const IBrush *a,
                                        const IBrush *b) noexcept;

/**
 * BorderBrush comparator ordered by `BorderBrush::getBorderId()` ascending
 * (falls back to `compareBrushNamesAsc`).
 */
[[nodiscard]] bool compareBorderBrushesByIdAsc(const IBrush *a,
                                               const IBrush *b) noexcept;

/**
 * Within-bucket comparator: `compareBorderBrushesByIdAsc` for `BorderBrush`,
 * `compareBrushNamesAsc` for all other brush types.
 */
[[nodiscard]] bool compareCatalogBrushesWithinBucket(const IBrush *a,
                                                     const IBrush *b) noexcept;

/**
 * Canonical cross-bucket catalog comparator:
 * 1) `brushCatalogBucketIndex(brush, true)` ascending (unknown buckets last),
 * 2) `compareBorderBrushesByIdAsc` for `BrushType::Border`,
 * 3) `compareBrushNamesAsc` otherwise.
 */
[[nodiscard]] bool compareCatalogBrushesCanonical(const IBrush *a,
                                                  const IBrush *b) noexcept;

} // namespace MapEditor::Brushes::Helpers
