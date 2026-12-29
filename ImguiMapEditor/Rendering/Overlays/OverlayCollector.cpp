#include "OverlayCollector.h"
#include "Domain/Tile.h"
#include "Domain/Item.h"
namespace MapEditor {
namespace Rendering {

bool OverlayCollector::needsTooltip(const Domain::Item* item) {
    if (!item) return false;
    return (item->getActionId() > 0 || item->getUniqueId() > 0 ||
            item->getDoorId() > 0 || !item->getText().empty() ||
            item->getTeleportDestination() != nullptr);
}

bool OverlayCollector::needsTooltip(const Domain::Tile* tile) {
    if (tile->hasSpawn()) return true;
    if (tile->hasGround() && needsTooltip(tile->getGround())) {
        return true;
    }
    return false;
}

} // namespace Rendering
} // namespace MapEditor
