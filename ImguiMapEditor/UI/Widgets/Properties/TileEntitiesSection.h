#pragma once

#include "UI/Widgets/Properties/TileStackTypes.h"

namespace MapEditor::UI::Properties::TileEntitiesSection {

inline constexpr float kEntityRowH = 38.0f;
inline constexpr float kEntityIconSz = 32.0f;
inline constexpr float kMarkerRowH = 38.0f;
inline constexpr float kMarkerIconSz = 32.0f;

[[nodiscard]] bool hasAny(const TileStackRenderContext &ctx) noexcept;

// Estimates preferred child-region height for the standalone bordered
// "Tile Entities & Markers" section, capped by max_height.
[[nodiscard]] float estimatePreferredHeight(const TileStackRenderContext &ctx,
                                            float max_height) noexcept;

// Renders the standalone bordered "Tile Entities & Markers" section (used by
// BrowseFieldDialog when always_show_entities_section == true).
void renderSection(const TileStackRenderContext &ctx,
                   const TileStackViewOptions &opts, float child_height,
                   TileStackAction &action);

// Renders Creature / Spawn / Waypoint / Town rows inline directly inside an
// already-open scroll child (used by BrowseTileWindow when
// always_show_entities_section == false; emits nothing if tile has none).
void renderInlineRows(const TileStackRenderContext &ctx,
                      const TileStackViewOptions &opts,
                      TileStackAction &action);

} // namespace MapEditor::UI::Properties::TileEntitiesSection
