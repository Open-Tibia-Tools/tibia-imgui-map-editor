#pragma once

#include <cstddef>
#include <cstdint>

namespace MapEditor::UI {

enum class EntitySortMode : uint8_t {
  DefaultAsc,
  AlphaAsc,
  AlphaDesc,
};

struct EntityListToolbarConfig {
  bool showExpandCollapse = false;
  const char *searchHint = "Search...";
};

struct EntityListToolbarResult {
  bool sortChanged = false;
  bool searchChanged = false;
  bool expandAllClicked = false;
  bool collapseAllClicked = false;
};

// Renders a compact Redux-style sort + optional expand/collapse + search +
// clear row using uniform square icon-only buttons with tooltips.
EntityListToolbarResult renderEntityListToolbar(
    const char *id, EntitySortMode &sortMode, char *searchBuf,
    size_t searchBufSize, const EntityListToolbarConfig &cfg = {});

} // namespace MapEditor::UI
