#pragma once

#include "Brushes/Core/IBrush.h"
#include "Domain/Tileset/Tileset.h"
#include "UI/Helpers/PaletteGridModel.h"

#include <cstddef>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
}

namespace MapEditor::UI {

/**
 * Returns true strictly for XML-loaded map brush types shown in the hardcoded
 * "All brushes" palette (excludes Raw, Placeholder, and technical/entity tools).
 */
[[nodiscard]] bool isXmlCatalogBrushType(Brushes::BrushType type) noexcept;

/**
 * Returns true if the brush is a usable XML-loaded brush (filters out empty
 * forward-declaration stubs with no items, borders, or preview lookId).
 */
[[nodiscard]] bool isUsableXmlBrush(const Brushes::IBrush *brush) noexcept;

struct AllBrushesBucket {
  Brushes::BrushType type = Brushes::BrushType::Ground;
  std::string displayName;
  std::unique_ptr<Domain::Tileset::Tileset> tileset;
  size_t totalCount = 0;
  size_t unassignedCount = 0;
};

struct AllBrushesCatalog {
  std::vector<AllBrushesBucket> buckets;
  std::vector<PaletteCrossBrushEntry> crossEntries;
  size_t totalBrushes = 0;
  size_t totalUnassigned = 0;
};

/**
 * Pure, ImGui-free builder grouping all usable XML-loaded named brushes from
 * `registry` into per-BrushType virtual tilesets, optionally filtering to
 * brushes not present in `assignedBrushes`. When `splitCreatures` is true,
 * Creature brushes are split into "Monsters" and "NPCs"; otherwise they are
 * grouped into a unified "Creatures" bucket.
 */
[[nodiscard]] AllBrushesCatalog buildAllBrushesCatalog(
    const Brushes::BrushRegistry *registry,
    const std::unordered_set<const Brushes::IBrush *> *assignedBrushes,
    bool unassignedOnly, bool splitCreatures = false);

} // namespace MapEditor::UI
