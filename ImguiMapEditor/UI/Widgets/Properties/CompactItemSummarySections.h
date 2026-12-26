#pragma once

#include "Services/Properties/PropertyTypes.h"
#include "UI/Widgets/Properties/ItemPropertySections.h"
#include "UI/Widgets/Properties/PropertyFormWidgets.h"

namespace MapEditor::Domain {
class Item;
} // namespace MapEditor::Domain

namespace MapEditor::UI::Properties {

// Renders compact aligned "Destination [X][Y][Z]" inputs plus side-by-side
// [Pick] and [Go To] native theme buttons aligned directly below for docked
// Tile Properties (Ctrl+V coordinate paste on focus; full preview opens via
// header Properties CTA).
void renderCompactTeleportDestination(
    Services::Properties::ItemPropertyEdit &edit,
    PropertyCommitMode commit_mode, const ItemSectionContext &ctx,
    float label_w, ItemSectionResult &res);

// Renders compact "Outfit" row with live 48x48 preview + Look/Mount/Direction
// summary for docked Tile Properties (full 3-col picker opens via header
// Properties CTA).
void renderCompactPodiumSummary(
    const Services::Properties::ItemPropertyEdit &edit,
    const ItemSectionContext &ctx, float label_w);

// Renders compact "Contents" row with up to 6 clickable 28x28 child thumbnails,
// a 28x28 quick-add [+] slot button, optional +N overflow badge, and used/cap
// counter for docked Tile Properties.
void renderCompactContainerSummary(
    const Domain::Item &item,
    const Services::Properties::ItemPropertyCapabilities &caps,
    const ItemSectionContext &ctx, float label_w, ItemSectionResult &res);

} // namespace MapEditor::UI::Properties
