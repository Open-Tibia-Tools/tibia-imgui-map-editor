#pragma once

#include "Core/FlatHashMap.h"
#include "Rendering/Sprites/SpriteVisualSignatureCache.h"
#include <cstdint>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
class GroundBrush;
class WallBrush;
} // namespace Brushes

namespace Domain {
class Item;
class ItemDefinition;
using ItemType = ItemDefinition;
} // namespace Domain

namespace Services {
class ClientDataService;
class SpriteManager;
} // namespace Services

namespace Rendering {

struct MagicWandTarget;

enum class VisualCategory : uint8_t {
  None,
  Ground,
  Border,
  WallOrStructure,
  WallDecoration,
  Object,
};

/**
 * Category-gated, memoized color-palette matcher for Magic Wand.
 * Compares OKLab color palettes only within compatible structural
 * categories (so gray stone walls match stone railings but never gray floors),
 * and expands matched WallBrushes so their doors/windows come along.
 */
class MagicWandVisualMatcher {
public:
  [[nodiscard]] static VisualCategory
  classifyItem(const Domain::Item *item, const Domain::ItemType *def,
               const Brushes::BrushRegistry *registry, bool is_ground_slot);

  void initialize(const MagicWandTarget &target,
                  const Brushes::BrushRegistry *registry,
                  const Services::ClientDataService *client_data,
                  Services::SpriteManager *sprite_manager, float threshold);

  [[nodiscard]] bool isActive() const noexcept { return active_; }

  [[nodiscard]] bool isWallStructureSeed() const noexcept {
    return active_ && seed_category_ == VisualCategory::WallOrStructure;
  }

  [[nodiscard]] bool isGroundSeed() const noexcept {
    return active_ && seed_category_ == VisualCategory::Ground;
  }

  [[nodiscard]] bool matchesItem(const Domain::Item *item,
                                 bool is_ground_slot = false) const;

  [[nodiscard]] bool matchesGroundBorderItem(const Domain::Item *item) const;

private:
  [[nodiscard]] Rendering::SpriteVisualSignature
  computeItemSignature(uint16_t server_id) const;

  [[nodiscard]] Rendering::SpriteVisualSignature
  computeWallBrushSignature(const Brushes::WallBrush *wb) const;

  [[nodiscard]] Rendering::SpriteVisualSignature
  computeGroundBrushSignature(const Brushes::GroundBrush *gb) const;

  [[nodiscard]] bool matchesGroundBrush(const Brushes::GroundBrush *gb) const;

  [[nodiscard]] float
  computeMatchScore(const Rendering::SpriteVisualSignature &cand,
                    bool allow_anchor = false) const noexcept;

  const Brushes::BrushRegistry *registry_ = nullptr;
  const Services::ClientDataService *client_data_ = nullptr;
  Services::SpriteManager *sprite_manager_ = nullptr;
  VisualCategory seed_category_ = VisualCategory::None;
  Rendering::SpriteVisualSignature seed_sig_{};
  Rendering::SpriteVisualSignature anchor_sig_{};
  const Brushes::WallBrush *anchor_wb_ = nullptr;
  float threshold_ = 0.75f;
  bool active_ = false;
  mutable Core::FlatHashMap<uint32_t, bool> item_cache_;
  mutable Core::FlatHashMap<uint64_t, bool> wall_brush_cache_;
  mutable Core::FlatHashMap<uint64_t, bool> ground_brush_cache_;
  mutable Core::FlatHashMap<uint32_t, bool> ground_border_item_cache_;
};

} // namespace Rendering
} // namespace MapEditor
