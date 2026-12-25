#pragma once
#include "Brushes/Core/BrushBase.h"
#include "Domain/ItemType.h"

namespace MapEditor::Brushes {

/**
 * RAW Brush - Places a single item by ID.
 * 
 * The simplest brush type, used for direct item placement
 * from the palette. Matches RME's RAWBrush behavior.
 * 
 * Features:
 * - draw(): Adds item to tile
 * - undraw(): Removes items with matching ID
 * - ownsItem(): Checks if item has matching ID
 */
class RawBrush : public BrushBase {
public:
    static constexpr BrushType kStaticType = BrushType::Raw;

    /**
     * Construct a raw brush for the given item ID.
     * 
     * @param itemId Server item ID to place
     * @param type Optional cached ItemType for efficiency
     */
    explicit RawBrush(uint16_t itemId, const Domain::ItemType* type = nullptr);
    
    // ─── IBrush Implementation ────────────────────────────────────────────
    
    BrushType getType() const override { return kStaticType; }
    [[nodiscard]] BrushTraits getTraits() const override {
        return {.actionFamily = BrushActionFamily::GroundLike,
                .singleTileHistory = true,
                .supportsGeometricDrag = true,
                .canSmear = true,
                .previewKind = CanvasPreviewKind::RawItem};
    }
    uint16_t getPreviewItemId() const override { return itemId_; }
    
    bool draw(Domain::ChunkedMap& map, 
              Domain::Tile* tile,
              const DrawContext& ctx) override;
    
    bool undraw(Domain::ChunkedMap& map, 
                Domain::Tile* tile) override;
    
    bool ownsItem(const Domain::Item* item) const override;
    void collectOwnedItemIds(std::vector<uint16_t>& out) const override;
    
    // ─── RawBrush Specific ────────────────────────────────────────────────
    
    /**
     * Get the item ID this brush places.
     */
    uint16_t getItemId() const { return itemId_; }
    
    /**
     * Get the cached ItemType, if available.
     */
    const Domain::ItemType* getCachedType() const { return cachedType_; }
    
    /**
     * Set the cached ItemType for efficiency.
     */
    void setCachedType(const Domain::ItemType* type) { cachedType_ = type; }

    /**
     * Return true iff `type` qualifies for Simone-style RAW replacement
     * (non-OnTop `AlwaysOnBottom` item with `alwaysOnTopOrder() == 2`).
     */
    [[nodiscard]] static bool
    isSimoneReplaceable(const Domain::ItemType* type) noexcept {
        return type && !type->isOnTop() && type->isOnBottom() &&
               type->alwaysOnTopOrder() == 2;
    }
    
private:
    uint16_t itemId_;
    const Domain::ItemType* cachedType_;
};

} // namespace MapEditor::Brushes
