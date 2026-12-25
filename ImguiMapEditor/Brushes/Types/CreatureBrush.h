#pragma once
#include "Brushes/Core/IBrush.h"
#include "Domain/Outfit.h"
#include <string>

namespace MapEditor::Services {
class BrushSettingsService;
} // namespace MapEditor::Services

namespace MapEditor::Brushes {

  class CreatureBrush : public IBrush {
  public:
    static constexpr BrushType kStaticType = BrushType::Creature;

    explicit CreatureBrush(const std::string& name, const Domain::Outfit& outfit,
                           bool isNpc = false);
    ~CreatureBrush() override = default;

    // IBrush interface
    const std::string& getName() const override { return name_; }
    BrushType getType() const override { return kStaticType; }
    [[nodiscard]] BrushTraits getTraits() const override {
      return {.actionFamily = BrushActionFamily::PointLike,
              .singleTileHistory = true,
              .supportsGeometricDrag = false,
              .canSmear = true,
              .previewKind = CanvasPreviewKind::Creature,
              .requiresCanDrawGate = true};
    }
    [[nodiscard]] bool oneSizeFitsAll() const override { return true; }
    bool hasCollection() const override { return hasCollection_; }
    void setCollection() override { hasCollection_ = true; }
    uint32_t getLookId() const override { return static_cast<uint32_t>(outfit_.lookType); } // Used for preview
    BrushPreviewDescriptor getPreviewDescriptor() const override {
      return BrushPreviewDescriptor::creature(outfit_);
    }

    [[nodiscard]] bool canDraw(const Domain::ChunkedMap& map,
                               const Domain::Position& pos) const override;
    [[nodiscard]] bool
    canDrawWithSettings(const Domain::ChunkedMap& map,
                        const Domain::Position& pos,
                        const Services::BrushSettingsService* settings) const;

    bool draw(Domain::ChunkedMap& map, Domain::Tile* tile, const DrawContext& ctx) override;
    bool undraw(Domain::ChunkedMap& map, Domain::Tile* tile) override;

    size_t getMaxVariation() const override { return 4; }
    void setVariation(size_t index) override { direction_ = static_cast<uint8_t>(index % 4); }
    [[nodiscard]] size_t getVariation() const override { return direction_; }
    [[nodiscard]] bool isNpc() const noexcept { return isNpc_; }
    [[nodiscard]] const Domain::Outfit& getOutfit() const noexcept { return outfit_; }
    void setOutfit(const Domain::Outfit& outfit) noexcept { outfit_ = outfit; }
    void setSettingsService(Services::BrushSettingsService* settings) noexcept {
      settings_ = settings;
    }

  private:
    std::string name_;
    Domain::Outfit outfit_;
    uint8_t direction_ = 2; // 0=North, 1=East, 2=South, 3=West (default South)
    bool isNpc_ = false;
    bool hasCollection_ = false;
    Services::BrushSettingsService* settings_ = nullptr;
  };

} // namespace MapEditor::Brushes
