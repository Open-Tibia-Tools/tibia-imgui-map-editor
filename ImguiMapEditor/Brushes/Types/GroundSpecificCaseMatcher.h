#pragma once

#include <span>

namespace MapEditor::Domain {
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Brushes {

class BrushRegistry;
class GroundBrush;
class SpecificCaseBlock;

/**
 * Evaluates and applies `<specific>` ground-border matching and replacement
 * rules onto a tile after border clusters have been emitted.
 */
class GroundSpecificCaseMatcher {
public:
  struct WorkItem {
    const SpecificCaseBlock *specificCase = nullptr;
    const GroundBrush *ownerBrush = nullptr;
  };

  explicit GroundSpecificCaseMatcher(const BrushRegistry &registry) noexcept;

  void apply(Domain::Tile &tile, std::span<const WorkItem> specificCases) const;

private:
  const BrushRegistry &registry_;
};

} // namespace MapEditor::Brushes
