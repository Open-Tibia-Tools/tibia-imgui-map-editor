#include "MagicWandVisualMatcher.h"

#include "Rendering/Selection/MagicWandTargetResolver.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <string_view>
#include <vector>

namespace MapEditor::Rendering {

namespace {

constexpr size_t kMaxPooledItems = 4u;
constexpr size_t kMaxBaseSprites = 16u;

const Domain::ItemType *
lookupDef(const Domain::Item *item,
          const Services::ClientDataService *client_data) noexcept {
  if (!item) {
    return nullptr;
  }
  if (const auto *cached = item->getType()) {
    return cached;
  }
  return client_data ? client_data->getItemTypeByServerId(item->getServerId())
                     : nullptr;
}

bool isFloorChangeDef(const Domain::ItemType *def) noexcept {
  if (!def) {
    return false;
  }
  using Domain::ItemFlag;
  return def->floor_change || def->floor_change_down ||
         def->floor_change_north || def->floor_change_south ||
         def->floor_change_east || def->floor_change_west ||
         def->hasFlag(ItemFlag::FloorChange) ||
         def->hasFlag(ItemFlag::FloorChangeDown) ||
         def->hasFlag(ItemFlag::FloorChangeNorth) ||
         def->hasFlag(ItemFlag::FloorChangeSouth) ||
         def->hasFlag(ItemFlag::FloorChangeEast) ||
         def->hasFlag(ItemFlag::FloorChangeWest);
}

bool containsSubstringCI(std::string_view haystack, std::string_view needle) noexcept {
  if (needle.empty() || haystack.size() < needle.size()) {
    return false;
  }
  auto toLower = [](char c) noexcept -> unsigned char {
    unsigned char u = static_cast<unsigned char>(c);
    return (u >= 'A' && u <= 'Z') ? static_cast<unsigned char>(u + ('a' - 'A')) : u;
  };
  for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
    bool match = true;
    for (size_t j = 0; j < needle.size(); ++j) {
      if (toLower(haystack[i + j]) != toLower(needle[j])) {
        match = false;
        break;
      }
    }
    if (match) {
      return true;
    }
  }
  return false;
}

bool isArchwayOrPassageDef(const Domain::ItemType *def) noexcept {
  if (!def || def->isGround() || def->isMoveable() || def->isPickupable() ||
      def->name.empty()) {
    return false;
  }
  return containsSubstringCI(def->name, "archway") ||
         containsSubstringCI(def->name, "doorway") ||
         containsSubstringCI(def->name, "gateway");
}

const Brushes::WallBrush *
findWallBrushForItem(const Brushes::BrushRegistry *registry, uint16_t sid) {
  if (!registry) {
    return nullptr;
  }
  for (const Brushes::IBrush *brush : registry->getBrushesForItem(sid)) {
    if (brush && brush->getType() == Brushes::BrushType::Wall) {
      if (const auto *wb = Brushes::asBrush<Brushes::WallBrush>(brush)) {
        return wb;
      }
    }
  }
  return nullptr;
}

} // namespace

VisualCategory MagicWandVisualMatcher::classifyItem(
    const Domain::Item *item, const Domain::ItemType *def,
    const Brushes::BrushRegistry *registry, bool is_ground_slot) {
  if (!item) {
    return VisualCategory::None;
  }
  if (is_ground_slot || (def && def->isGround())) {
    return VisualCategory::Ground;
  }

  const uint16_t sid = item->getServerId();
  if (registry) {
    bool has_wall_deco = false;
    bool has_object_brush = false;
    for (const Brushes::IBrush *brush : registry->getBrushesForItem(sid)) {
      if (!brush) {
        continue;
      }
      const auto type = brush->getType();
      if (type == Brushes::BrushType::Wall ||
          type == Brushes::BrushType::Door) {
        return VisualCategory::WallOrStructure;
      }
      if (type == Brushes::BrushType::WallDecoration) {
        has_wall_deco = true;
      } else if (type == Brushes::BrushType::Doodad ||
                 type == Brushes::BrushType::Table ||
                 type == Brushes::BrushType::Carpet) {
        has_object_brush = true;
      }
    }
    if (has_wall_deco) {
      return VisualCategory::WallDecoration;
    }
    if (isArchwayOrPassageDef(def)) {
      return VisualCategory::WallOrStructure;
    }
    if (has_object_brush) {
      return VisualCategory::Object;
    }
  }

  if (isArchwayOrPassageDef(def) || (def && (def->isWall() || def->isDoor()))) {
    return VisualCategory::WallOrStructure;
  }
  if ((registry && registry->getBorderItemMetadata(sid) != nullptr) ||
      (def && def->isBorder() && !def->isBlocking())) {
    return VisualCategory::Border;
  }
  if (!def) {
    return VisualCategory::Object;
  }
  if (def->isBlocking() && !def->isMoveable() && !def->isPickupable() &&
      !def->isBed() && !def->isContainer() && !def->isHangable() &&
      !def->isTeleport() && !def->isMagicField() && !def->isDepot() &&
      !def->isMailbox() && !def->isTrashHolder() && !isFloorChangeDef(def)) {
    return VisualCategory::WallOrStructure;
  }
  return VisualCategory::Object;
}

Rendering::SpriteVisualSignature
MagicWandVisualMatcher::computeItemSignature(uint16_t server_id) const {
  Rendering::SpriteVisualSignature acc;
  if (!client_data_ || !sprite_manager_ || server_id == 0) {
    return acc;
  }
  const auto *def = client_data_->getItemTypeByServerId(server_id);
  if (!def || def->sprite_ids.empty()) {
    return acc;
  }
  const size_t base_area =
      static_cast<size_t>(std::max<uint8_t>(1, def->width)) *
      static_cast<size_t>(std::max<uint8_t>(1, def->height));
  const size_t count = std::min(
      def->sprite_ids.size(), std::clamp<size_t>(base_area, 1u, kMaxBaseSprites));

  Rendering::SpriteVisualSignature sig;
  size_t accumulated = 0;
  for (size_t i = 0; i < count; ++i) {
    if (sprite_manager_->getOrComputeVisualSignature(def->sprite_ids[i], sig)) {
      acc.accumulate(sig);
      ++accumulated;
    }
  }
  if (accumulated == 0) {
    if (const uint32_t first_id = def->getFirstSpriteId(); first_id != 0) {
      if (sprite_manager_->getOrComputeVisualSignature(first_id, sig)) {
        acc.accumulate(sig);
      }
    }
  }
  (void)acc.finalizeAccumulated();
  return acc;
}

Rendering::SpriteVisualSignature
MagicWandVisualMatcher::computeWallBrushSignature(
    const Brushes::WallBrush *wb) const {
  Rendering::SpriteVisualSignature acc;
  if (!wb) {
    return acc;
  }
  std::vector<uint16_t> ids;
  wb->collectOwnedItemIds(ids);
  size_t accumulated = 0;
  for (const uint16_t id : ids) {
    if (accumulated >= kMaxPooledItems) {
      break;
    }
    const auto sig = computeItemSignature(id);
    if (sig.valid) {
      acc.accumulate(sig);
      ++accumulated;
    }
  }
  (void)acc.finalizeAccumulated();
  return acc;
}

Rendering::SpriteVisualSignature
MagicWandVisualMatcher::computeGroundBrushSignature(
    const Brushes::GroundBrush *gb) const {
  Rendering::SpriteVisualSignature acc;
  if (!gb) {
    return acc;
  }
  const auto &ground_items = gb->getGroundItems();
  auto poolPass = [&](bool allow_zero) {
    size_t accumulated = 0;
    for (const auto &[id, chance] : ground_items) {
      if (!allow_zero && chance == 0) continue;
      if (accumulated >= kMaxPooledItems) break;
      if (const auto sig = computeItemSignature(id); sig.valid) {
        acc.accumulate(sig);
        ++accumulated;
      }
    }
    return accumulated;
  };
  if (poolPass(false) == 0) (void)poolPass(true);
  (void)acc.finalizeAccumulated();
  return acc;
}

bool MagicWandVisualMatcher::matchesGroundBrush(
    const Brushes::GroundBrush *gb) const {
  if (!active_ || !gb) {
    return false;
  }
  const uint64_t key = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(gb));
  if (const bool *cached = ground_brush_cache_.find(key)) {
    return *cached;
  }
  const auto gb_sig = computeGroundBrushSignature(gb);
  const bool matched = gb_sig.valid && computeMatchScore(gb_sig) >= threshold_;
  ground_brush_cache_.tryEmplace(key, matched);
  return matched;
}

void MagicWandVisualMatcher::initialize(
    const MagicWandTarget &target, const Brushes::BrushRegistry *registry,
    const Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager, float threshold) {
  registry_ = registry;
  client_data_ = client_data;
  sprite_manager_ = sprite_manager;
  threshold_ = std::clamp(threshold, 0.50f, 0.95f);
  seed_category_ = VisualCategory::None;
  seed_sig_ = {};
  anchor_sig_ = {};
  anchor_wb_ = nullptr;
  active_ = false;
  item_cache_.clear();
  wall_brush_cache_.clear();
  ground_brush_cache_.clear();
  ground_border_item_cache_.clear();

  if (!target.isValid() || target.kind == MagicWandTargetKind::Creature ||
      !client_data_ || !sprite_manager_) {
    return;
  }

  bool is_wall_border_seed = false;
  switch (target.kind) {
  case MagicWandTargetKind::GroundBrush: {
    const auto *def = client_data_->getItemTypeByServerId(target.item_id);
    if (!target.clicked_ground_slot && def && (def->isWall() || def->isDoor())) {
      seed_category_ = VisualCategory::WallOrStructure;
      is_wall_border_seed = true;
    } else {
      seed_category_ = VisualCategory::Ground;
    }
    break;
  }
  case MagicWandTargetKind::WallBrush:
    seed_category_ = (target.wall_brush &&
                      target.wall_brush->getType() ==
                          Brushes::BrushType::WallDecoration)
                         ? VisualCategory::WallDecoration
                         : VisualCategory::WallOrStructure;
    break;
  case MagicWandTargetKind::CarpetBrush:
  case MagicWandTargetKind::TableBrush:
  case MagicWandTargetKind::DoodadBrush:
    seed_category_ = VisualCategory::Object;
    break;
  case MagicWandTargetKind::ItemFamily: {
    Domain::Item probe(target.item_id);
    const auto *def = client_data_->getItemTypeByServerId(target.item_id);
    seed_category_ =
        classifyItem(&probe, def, registry_, target.clicked_ground_slot);
    break;
  }
  case MagicWandTargetKind::Creature:
  case MagicWandTargetKind::None:
    return;
  }

  if (target.kind == MagicWandTargetKind::WallBrush &&
      seed_category_ == VisualCategory::WallOrStructure) {
    Rendering::SpriteVisualSignature acc;
    size_t accumulated = 0;
    if (!target.wall_family.empty()) {
      for (const auto *wb : target.wall_family) {
        if (accumulated >= kMaxPooledItems) {
          break;
        }
        const auto sig = computeWallBrushSignature(wb);
        if (sig.valid) {
          acc.accumulate(sig);
          ++accumulated;
        }
      }
    } else if (target.wall_brush) {
      const auto sig = computeWallBrushSignature(target.wall_brush);
      if (sig.valid) {
        acc.accumulate(sig);
      }
    }
    seed_sig_ = acc.finalizeAccumulated()
                    ? acc
                    : computeItemSignature(target.item_id);
  } else if (target.kind == MagicWandTargetKind::GroundBrush &&
             !is_wall_border_seed && target.ground_brush) {
    const auto gb_sig = computeGroundBrushSignature(target.ground_brush);
    seed_sig_ = gb_sig.valid ? gb_sig : computeItemSignature(target.item_id);
  } else {
    seed_sig_ = computeItemSignature(target.item_id);
  }

  active_ = seed_sig_.valid && seed_category_ != VisualCategory::None;
  if (active_ && target.kind != MagicWandTargetKind::WallBrush &&
      seed_category_ == VisualCategory::WallOrStructure && registry_) {
    float best_score = threshold_;
    Rendering::SpriteVisualSignature best_sig;
    const Brushes::WallBrush *best_wb = nullptr;
    for (const Brushes::IBrush *brush : registry_->getAllBrushes()) {
      if (!brush || brush->getType() != Brushes::BrushType::Wall) continue;
      const auto *wb = Brushes::asBrush<Brushes::WallBrush>(brush);
      if (!wb) continue;
      const auto wb_sig = computeWallBrushSignature(wb);
      if (!wb_sig.valid) continue;
      const float score =
          Rendering::SpriteVisualSignature::computeSimilarity(seed_sig_, wb_sig);
      if (score >= best_score) {
        best_score = score;
        best_sig = wb_sig;
        best_wb = wb;
      }
    }
    if (best_sig.valid) {
      anchor_sig_ = best_sig;
      anchor_wb_ = best_wb;
    }
  }
}

float MagicWandVisualMatcher::computeMatchScore(
    const Rendering::SpriteVisualSignature &cand,
    bool allow_anchor) const noexcept {
  float best = Rendering::SpriteVisualSignature::computeSimilarity(seed_sig_, cand);
  if (allow_anchor && anchor_sig_.valid) {
    best = std::max(
        best,
        Rendering::SpriteVisualSignature::computeSimilarity(anchor_sig_, cand));
  }
  return best;
}

bool MagicWandVisualMatcher::matchesItem(const Domain::Item *item,
                                         bool is_ground_slot) const {
  if (!active_ || !item) {
    return false;
  }
  const uint16_t sid = item->getServerId();
  const uint32_t cache_key =
      (static_cast<uint32_t>(sid) << 1) | (is_ground_slot ? 1u : 0u);
  if (const bool *cached = item_cache_.find(cache_key)) {
    return *cached;
  }

  const auto *def = lookupDef(item, client_data_);
  const VisualCategory cat =
      classifyItem(item, def, registry_, is_ground_slot);
  if (cat != seed_category_) {
    item_cache_.tryEmplace(cache_key, false);
    return false;
  }

  bool has_cand_wb = false;
  if (cat == VisualCategory::WallOrStructure && registry_) {
    if (const auto *cand_wb = findWallBrushForItem(registry_, sid)) {
      has_cand_wb = true;
      const uint64_t wb_key =
          static_cast<uint64_t>(reinterpret_cast<uintptr_t>(cand_wb));
      bool wb_match = false;
      if (const bool *wcached = wall_brush_cache_.find(wb_key)) {
        wb_match = *wcached;
      } else {
        const auto wb_sig = computeWallBrushSignature(cand_wb);
        wb_match = wb_sig.valid &&
                   computeMatchScore(wb_sig, cand_wb == anchor_wb_) >= threshold_;
        wall_brush_cache_.tryEmplace(wb_key, wb_match);
      }
      if (wb_match) {
        item_cache_.tryEmplace(cache_key, true);
        return true;
      }
      if (def && def->isDoor()) {
        item_cache_.tryEmplace(cache_key, false);
        return false;
      }
    }
  }

  if (cat == VisualCategory::Ground && registry_) {
    for (const Brushes::IBrush *brush : registry_->getBrushesForItem(sid)) {
      if (!brush || brush->getType() != Brushes::BrushType::Ground) continue;
      const auto *cand_gb = Brushes::asBrush<Brushes::GroundBrush>(brush);
      if (!cand_gb) continue;
      const auto &ground_items = cand_gb->getGroundItems();
      const bool is_ground_item = std::any_of(
          ground_items.begin(), ground_items.end(),
          [sid](const auto &entry) { return entry.first == sid; });
      if (is_ground_item && matchesGroundBrush(cand_gb)) {
        item_cache_.tryEmplace(cache_key, true);
        return true;
      }
    }
  }

  const auto cand_sig = computeItemSignature(sid);
  const bool matched =
      cand_sig.valid && computeMatchScore(cand_sig, !has_cand_wb) >= threshold_;
  item_cache_.tryEmplace(cache_key, matched);
  return matched;
}

bool MagicWandVisualMatcher::matchesGroundBorderItem(
    const Domain::Item *item) const {
  if (!isGroundSeed() || !item || !registry_) {
    return false;
  }
  const uint16_t sid = item->getServerId();
  const uint32_t key = static_cast<uint32_t>(sid);
  if (const bool *cached = ground_border_item_cache_.find(key)) {
    return *cached;
  }
  if (const auto *def = lookupDef(item, client_data_); def && def->isGround()) {
    ground_border_item_cache_.tryEmplace(key, false);
    return false;
  }
  for (const Brushes::IBrush *brush : registry_->getBrushesForItem(sid)) {
    if (!brush || brush->getType() != Brushes::BrushType::Ground) continue;
    const auto *cand_gb = Brushes::asBrush<Brushes::GroundBrush>(brush);
    if (cand_gb && cand_gb->isBorderItem(sid) && matchesGroundBrush(cand_gb)) {
      ground_border_item_cache_.tryEmplace(key, true);
      return true;
    }
  }
  ground_border_item_cache_.tryEmplace(key, false);
  return false;
}

} // namespace MapEditor::Rendering
