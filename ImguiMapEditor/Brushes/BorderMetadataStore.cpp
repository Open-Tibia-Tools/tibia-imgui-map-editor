#include "BorderMetadataStore.h"

#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Utils/AsciiStringUtils.h"
#include <algorithm>
#include <limits>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Brushes {

namespace {

[[nodiscard]] constexpr uint16_t asUint16OrZero(uint32_t value) noexcept {
  return (value == 0u || value > std::numeric_limits<uint16_t>::max())
             ? uint16_t{0}
             : static_cast<uint16_t>(value);
}

} // namespace

std::unique_ptr<BorderBrush>
BorderMetadataStore::registerTemplate(uint32_t id, BorderBlock border,
                                      BrushRegistry &ownerRegistry) {
  if (id == 0) {
    return nullptr;
  }
  if (templates_.contains(id)) {
    spdlog::warn("[BorderMetadataStore] Duplicate border template id {}; "
                 "keeping existing template",
                 id);
    return nullptr;
  }

  auto borderBrush = std::make_unique<BorderBrush>(id, ownerRegistry);
  bool hasAnyItem = false;
  for (size_t index = 1; index < BorderBlock::kEdgeTypeCount; ++index) {
    const auto edge = static_cast<EdgeType>(index);
    for (const auto &[itemId, chance] : border.getItems(edge)) {
      if (const uint16_t narrowed = asUint16OrZero(itemId); narrowed != 0) {
        borderBrush->addAlignedItem(edge, narrowed, chance);
        hasAnyItem = true;
      }
    }
  }
  if (!hasAnyItem) {
    return nullptr;
  }

  border.setTemplateId(id);
  registerBlockMetadata(border);
  auto [insertedIt, _] = templates_.emplace(id, std::move(border));
  if (const uint16_t firstId =
          asUint16OrZero(insertedIt->second.getFirstItemId());
      firstId != 0) {
    borderBrush->setFirstInsertedItemId(firstId);
  }
  return borderBrush;
}

void BorderMetadataStore::registerBorderBrush(uint32_t borderId,
                                              BorderBrush *brush) {
  if (borderId != 0 && brush) {
    brushes_by_id_[borderId] = brush;
  }
}

void BorderMetadataStore::unregisterBorderBrush(const IBrush *brush) noexcept {
  if (!brush) {
    return;
  }
  std::erase_if(brushes_by_id_,
                [brush](const auto &entry) { return entry.second == brush; });
}

void BorderMetadataStore::registerBlockMetadata(const BorderBlock &border) {
  const uint16_t groundEquivalent = asUint16OrZero(border.getGroundEquivalent());
  for (size_t index = 0; index < BorderBlock::kEdgeTypeCount; ++index) {
    const auto edge = static_cast<EdgeType>(index);
    if (!border.hasItemsFor(edge)) {
      continue;
    }
    for (const auto &[itemId, _] : border.getItems(edge)) {
      if (const uint16_t narrowed = asUint16OrZero(itemId); narrowed != 0) {
        registerItemMetadata(
            narrowed,
            BorderItemMetadata{.group = border.getGroup(),
                               .alignment = edge,
                               .groundEquivalent = groundEquivalent,
                               .isOptional = border.isOptional(),
                               .primaryTemplateId = border.getTemplateId()});
      }
    }
  }
}

void BorderMetadataStore::registerItemMetadata(uint16_t itemId,
                                               BorderItemMetadata metadata) {
  if (itemId == 0) {
    return;
  }
  markMetadataBit(itemId);
  if (metadata.isOptional) {
    markOptionalBit(itemId);
  }

  auto [it, inserted] = item_metadata_.try_emplace(itemId, metadata);
  if (inserted) {
    return;
  }

  const bool sameOrUnassignedTemplate =
      it->second.primaryTemplateId == 0 || metadata.primaryTemplateId == 0 ||
      it->second.primaryTemplateId == metadata.primaryTemplateId;
  if (it->second.primaryTemplateId == 0 && metadata.primaryTemplateId != 0) {
    it->second.primaryTemplateId = metadata.primaryTemplateId;
  }
  if (sameOrUnassignedTemplate && it->second.group == 0 &&
      metadata.group != 0) {
    it->second.group = metadata.group;
  }
  if (it->second.alignment == EdgeType::None &&
      metadata.alignment != EdgeType::None) {
    it->second.alignment = metadata.alignment;
  }
  if (metadata.isOptional) {
    it->second.isOptional = true;
  }
  if (it->second.groundEquivalent == 0 && metadata.groundEquivalent != 0) {
    it->second.groundEquivalent = metadata.groundEquivalent;
  } else if (it->second.groundEquivalent != 0 &&
             metadata.groundEquivalent != 0 &&
             it->second.groundEquivalent != metadata.groundEquivalent) {
    // Defer conflict warning until bindBorderMetadataToStore() where
    // ItemType::isGround() is known, avoiding spurious warnings on shared
    // non-ground border overlays (e.g. Banuta corner 3189 in 7.60/8.00).
    if (it->second.conflictingGroundEquivalent == 0) {
      it->second.conflictingGroundEquivalent = metadata.groundEquivalent;
    }
  }
}

void BorderMetadataStore::registerWallHateMeItem(uint16_t itemId) {
  if (itemId != 0) {
    wall_hate_me_items_.insert(itemId);
  }
}

bool BorderMetadataStore::isWallHateMeItem(uint16_t itemId) const noexcept {
  return wall_hate_me_items_.contains(itemId);
}

bool BorderMetadataStore::isRegisteredBorderItem(
    uint16_t itemId, std::span<const IBrush *const> itemBrushes) const {
  if (itemId == 0) {
    return false;
  }
  if (hasMetadataBit(itemId)) {
    return true;
  }
  for (const IBrush *brush : itemBrushes) {
    if (brush && brush->getType() == BrushType::Ground &&
        static_cast<const GroundBrush *>(brush)->isBorderItem(itemId)) {
      return true;
    }
  }
  return false;
}

bool BorderMetadataStore::isOptionalBorderItem(
    uint16_t itemId, std::span<const IBrush *const> itemBrushes) const {
  if (itemId == 0) {
    return false;
  }
  if (hasOptionalItemBit(itemId)) {
    return true;
  }
  if (const auto *meta = getItemMetadata(itemId); meta && meta->isOptional) {
    return true;
  }
  for (const IBrush *brush : itemBrushes) {
    if (!brush || brush->getType() != BrushType::Ground) {
      continue;
    }
    const auto *gb = static_cast<const GroundBrush *>(brush);
    if (!gb->getOptionalBorder().has_value()) {
      continue;
    }
    const auto &opt = *gb->getOptionalBorder();
    for (size_t i = 0; i < BorderBlock::kEdgeTypeCount; ++i) {
      for (const auto &[id, _] : opt.getItems(static_cast<EdgeType>(i))) {
        if (id == itemId) {
          return true;
        }
      }
    }
  }
  return false;
}

const BorderBlock *BorderMetadataStore::getTemplate(uint32_t id) const {
  const auto it = templates_.find(id);
  return it != templates_.end() ? &it->second : nullptr;
}

BorderBrush *BorderMetadataStore::getBorderBrush(uint32_t borderId) noexcept {
  const auto it = brushes_by_id_.find(borderId);
  return it != brushes_by_id_.end() ? it->second : nullptr;
}

const BorderBrush *
BorderMetadataStore::getBorderBrush(uint32_t borderId) const noexcept {
  const auto it = brushes_by_id_.find(borderId);
  return it != brushes_by_id_.end() ? it->second : nullptr;
}

const BorderMetadataStore::BorderItemMetadata *
BorderMetadataStore::getItemMetadata(uint16_t itemId) const {
  const auto it = item_metadata_.find(itemId);
  return it != item_metadata_.end() ? &it->second : nullptr;
}

namespace {

template <typename GroundPtr, typename CandidatePtr>
[[nodiscard]] std::vector<GroundPtr> collectGroundBrushesUsingBorder(
    uint32_t borderId, uint16_t fallbackServerId,
    std::span<CandidatePtr> candidates) {
  if (borderId == 0 && fallbackServerId == 0) {
    return {};
  }

  std::vector<GroundPtr> matches;
  for (CandidatePtr brush : candidates) {
    if (!brush || brush->getType() != BrushType::Ground) {
      continue;
    }
    auto gb = static_cast<GroundPtr>(brush);
    if (gb->getName().empty()) {
      continue;
    }
    bool usesBorder = false;
    if (borderId != 0) {
      for (const auto &rule : gb->getBorderRules()) {
        if (rule.block.getTemplateId() == borderId) {
          usesBorder = true;
          break;
        }
      }
      if (!usesBorder) {
        if (const auto &opt = gb->getOptionalBorder();
            opt.has_value() && opt->getTemplateId() == borderId) {
          usesBorder = true;
        }
      }
    }
    if (!usesBorder && fallbackServerId != 0 &&
        gb->isBorderItem(fallbackServerId)) {
      usesBorder = true;
    }
    if (usesBorder) {
      matches.push_back(gb);
    }
  }

  std::sort(matches.begin(), matches.end(),
            [](const GroundBrush *a, const GroundBrush *b) {
              const int cmp =
                  Utils::compareIgnoreCaseAscii(a->getName(), b->getName());
              if (cmp != 0) {
                return cmp < 0;
              }
              return a->getName() != b->getName() ? a->getName() < b->getName()
                                                  : a < b;
            });
  matches.erase(std::unique(matches.begin(), matches.end()), matches.end());
  return matches;
}

} // namespace

std::vector<GroundBrush *> BorderMetadataStore::getGroundBrushesUsingBorder(
    uint32_t borderId, uint16_t fallbackServerId,
    std::span<IBrush *const> candidates) {
  return collectGroundBrushesUsingBorder<GroundBrush *>(
      borderId, fallbackServerId, candidates);
}

std::vector<const GroundBrush *>
BorderMetadataStore::getGroundBrushesUsingBorder(
    uint32_t borderId, uint16_t fallbackServerId,
    std::span<const IBrush *const> candidates) const {
  return collectGroundBrushesUsingBorder<const GroundBrush *>(
      borderId, fallbackServerId, candidates);
}

void BorderMetadataStore::bindBorderMetadataToStore(
    Domain::ItemDefinitionStore &store) const {
  // Clear stale bindings so material reloads stay idempotent. We bind
  // editor-only border flags (is_registered_border and border_base_ground_id)
  // without mutating client OTB/DAT flags (AlwaysOnBottom / always_on_top_order).
  store.clearBorderBindings();

  for (const auto &[itemId, metadata] : item_metadata_) {
    if (itemId == 0) {
      continue;
    }
    const auto *itemType = store.getItemTypeByServerId(itemId);
    if (!itemType) {
      continue;
    }

    store.setRegisteredBorder(itemId, true);
    if (metadata.isOptional) {
      store.setOptionalBorder(itemId, true);
    }

    if (metadata.groundEquivalent == 0 || !itemType->isGround()) {
      continue;
    }
    if (metadata.conflictingGroundEquivalent != 0) {
      spdlog::warn("[BorderMetadataStore] Border item {} has conflicting "
                   "ground_equivalent metadata (existing base={}, conflicting base={})",
                   itemId, metadata.groundEquivalent,
                   metadata.conflictingGroundEquivalent);
    }
    if (itemType->border_base_ground_id != 0 &&
        itemType->border_base_ground_id != metadata.groundEquivalent) {
      spdlog::warn("[BorderMetadataStore] Border item {} has conflicting "
                   "ground_equivalent binding (existing base={}, new base={})",
                   itemId, itemType->border_base_ground_id,
                   metadata.groundEquivalent);
      continue;
    }
    if (itemType->border_base_ground_id != metadata.groundEquivalent) {
      store.setBorderBaseGroundId(itemId, metadata.groundEquivalent);
    }
  }
  store.markBorderBindingsApplied();
}

void BorderMetadataStore::clear() noexcept {
  templates_.clear();
  brushes_by_id_.clear();
  item_metadata_.clear();
  metadata_item_bits_.fill(0u);
  optional_item_bits_.fill(0u);
  wall_hate_me_items_.clear();
}

} // namespace MapEditor::Brushes
