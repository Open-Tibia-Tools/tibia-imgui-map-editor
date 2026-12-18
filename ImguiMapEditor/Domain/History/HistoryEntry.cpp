#include "HistoryEntry.h"
#include "../Item.h"
#include "../ItemDefinitionStore.h"
#include <spdlog/spdlog.h>

namespace MapEditor::Domain::History {

HistoryEntry::HistoryEntry(const std::string& description, ActionType type)
    : description_(description)
    , type_(type) {
}

void HistoryEntry::addBeforeSnapshot(TileSnapshot snapshot) {
    beforeSnapshots_.push_back(std::move(snapshot));
}

void HistoryEntry::addAfterSnapshot(TileSnapshot snapshot) {
    afterSnapshots_.push_back(std::move(snapshot));
}

void HistoryEntry::compress(bool enable) {
    if (!enable || compressed_) return;
    
    // Compress BEFORE snapshots
    beforeOriginalSizes_.reserve(beforeSnapshots_.size());
    for (auto& snapshot : beforeSnapshots_) {
        size_t original_size = snapshot.data().size();
        beforeOriginalSizes_.push_back(original_size);
        
        if (original_size > 64) {  // Only compress if worth it
            auto compressed = TileSnapshotCodec::compress(snapshot.data());
            snapshot.setData(std::move(compressed));
        }
    }
    
    // Compress AFTER snapshots
    afterOriginalSizes_.reserve(afterSnapshots_.size());
    for (auto& snapshot : afterSnapshots_) {
        size_t original_size = snapshot.data().size();
        afterOriginalSizes_.push_back(original_size);
        
        if (original_size > 64) {
            auto compressed = TileSnapshotCodec::compress(snapshot.data());
            snapshot.setData(std::move(compressed));
        }
    }
    
    compressed_ = true;
}

namespace {
void resolveItemTypesRecursive(Item* item, const ItemDefinitionStore* itemStore) {
    if (!item || !itemStore) {
        return;
    }
    if (!item->getType()) {
        const ItemType* type = itemStore->getItemTypeByServerId(item->getServerId());
        item->setType(type);
    }
    for (auto& child : item->getContainerItems()) {
        resolveItemTypesRecursive(child.get(), itemStore);
    }
}
}

void HistoryEntry::applySnapshots(ChunkedMap* map, 
                                   const std::vector<TileSnapshot>& snapshots,
                                   const std::vector<size_t>& originalSizes,
                                   const ItemDefinitionStore* itemStore) {
    for (size_t i = 0; i < snapshots.size(); ++i) {
        TileSnapshot snapshot = snapshots[i];  // Copy for decompression
        
        // Decompress if needed
        if (compressed_ && i < originalSizes.size() && originalSizes[i] > 64) {
            auto decompressed = TileSnapshotCodec::decompress(
                snapshot.data(), originalSizes[i]);
            snapshot.setData(std::move(decompressed));
        }
        
        // Restore tile
        auto tile = snapshot.restore();
        const Position& pos = snapshot.getPosition();
        
        if (tile) {
            // CRITICAL: Resolve ItemTypes for all items in this tile
            // Without this, items won't render and ground detection fails
            if (itemStore) {
                // Resolve ground item type
                if (tile->hasGround()) {
                    resolveItemTypesRecursive(tile->getGround(), itemStore);
                }
                
                // Resolve stacked items types using getItem(index) for non-const access
                for (size_t j = 0; j < tile->getItemCount(); ++j) {
                    resolveItemTypesRecursive(tile->getItem(j), itemStore);
                }
            }
            
            // Replace tile in map
            map->setTile(pos, std::move(tile));
        } else {
            // Remove tile (snapshot was empty)
            map->removeTile(pos);
        }
    }
}

void HistoryEntry::undo(ChunkedMap* map, const ItemDefinitionStore* itemStore,
                        Selection::ISelectionSnapshotProvider* selection) {
    // Restore tile states
    applySnapshots(map, beforeSnapshots_, beforeOriginalSizes_, itemStore);
    
    // Restore selection state if captured
    if (selection && selection_before_.has_value()) {
        selection->restoreSnapshot(*selection_before_);
    }
}

void HistoryEntry::redo(ChunkedMap* map, const ItemDefinitionStore* itemStore,
                        Selection::ISelectionSnapshotProvider* selection) {
    // Restore tile states
    applySnapshots(map, afterSnapshots_, afterOriginalSizes_, itemStore);
    
    // Restore selection state if captured
    if (selection && selection_after_.has_value()) {
        selection->restoreSnapshot(*selection_after_);
    }
}

std::vector<Position> HistoryEntry::getAffectedPositions() const {
    std::vector<Position> positions;
    positions.reserve(beforeSnapshots_.size());
    for (const auto& s : beforeSnapshots_) {
        positions.push_back(s.getPosition());
    }
    return positions;
}

size_t HistoryEntry::memsize() const {
    size_t size = sizeof(*this);
    size += description_.capacity();
    
    for (const auto& s : beforeSnapshots_) {
        size += s.memsize();
    }
    for (const auto& s : afterSnapshots_) {
        size += s.memsize();
    }
    
    size += beforeOriginalSizes_.capacity() * sizeof(size_t);
    size += afterOriginalSizes_.capacity() * sizeof(size_t);
    
    return size;
}

} // namespace MapEditor::Domain::History
