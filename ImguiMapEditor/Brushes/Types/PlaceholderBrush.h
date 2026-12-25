#pragma once
#include "Brushes/Core/IBrush.h"
#include <string>

namespace MapEditor::Brushes {

    class PlaceholderBrush : public IBrush {
    public:
        static constexpr BrushType kStaticType = BrushType::Placeholder;

        explicit PlaceholderBrush(const std::string& name) : name_(name) {}
        ~PlaceholderBrush() override = default;

        const std::string& getName() const override { return name_; }
        BrushType getType() const override { return kStaticType; }
        [[nodiscard]] BrushTraits getTraits() const override {
            return {.actionFamily = BrushActionFamily::PointLike,
                    .singleTileHistory = false,
                    .supportsGeometricDrag = false,
                    .canSmear = false,
                    .previewKind = CanvasPreviewKind::None};
        }
        uint32_t getLookId() const override { return 0; } // No ID
        
        bool isDraggable() const override { return false; }
        bool hasCollection() const override { return hasCollection_; }
        void setCollection() override { hasCollection_ = true; }
        
        bool draw(Domain::ChunkedMap&, Domain::Tile*, const DrawContext&) override { return false; }
        bool undraw(Domain::ChunkedMap&, Domain::Tile*) override { return false; }

    private:
        std::string name_;
        bool hasCollection_ = false;
    };

} // namespace MapEditor::Brushes
