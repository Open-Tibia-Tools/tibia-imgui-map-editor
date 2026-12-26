#pragma once

#include "Services/Properties/PropertyTypes.h"
#include "UI/Widgets/Properties/ItemPropertySections.h"
#include "UI/Widgets/Properties/PropertyFormWidgets.h"

namespace MapEditor::Domain {
class Item;
} // namespace MapEditor::Domain

namespace MapEditor::UI::Properties {

// Renders compact aligned "Destination [X][Y][Z]" inputs for docked Tile
// Properties (Ctrl+V coordinate paste on focus; Pick/GoTo live in pane footer).
void renderCompactTeleportDestination(
    Services::Properties::ItemPropertyEdit &edit,
    PropertyCommitMode commit_mode, const ItemSectionContext &ctx,
    float label_w, ItemSectionResult &res);

// Renders compact "Outfit" row with live 48x48 preview + Look/Mount/Direction
// summary for docked Tile Properties (full 3-col picker opens via Customize).
void renderCompactPodiumSummary(
    const Services::Properties::ItemPropertyEdit &edit,
    const Services::Properties::ItemPropertyCapabilities &caps,
    const ItemSectionContext &ctx, float label_w);

// Renders compact "Contents" row with up to 6 clickable 28x28 child thumbnails
// and used/cap counter for docked Tile Properties (clicking a thumbnail emits
// open_properties_instance_id to open floating EntityPropertiesWindow).
void renderCompactContainerSummary(
    const Domain::Item &item,
    const Services::Properties::ItemPropertyCapabilities &caps,
    const ItemSectionContext &ctx, float label_w, ItemSectionResult &res);

} // namespace MapEditor::UI::Properties
