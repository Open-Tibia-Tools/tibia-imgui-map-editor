#include "BrushRegistry.h"
#include "Types/CreatureBrush.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Types/BorderBrush.h"
#include "Types/GroundBrush.h"
#include "Types/PlaceholderBrush.h"
#include "Types/RawBrush.h"
#include "Utils/AsciiStringUtils.h"
#include <algorithm>
#include <limits>
#include <spdlog/spdlog.h>

namespace MapEditor::Brushes {

uint16_t asUint16OrZero(uint32_t value);

void BrushRegistry::registerBorderTemplate(uint32_t id, BorderBlock border) {
    if (id == 0) {
        return;
    }
    if (border_templates_.contains(id)) {
        spdlog::warn("[BrushRegistry] Duplicate border template id {}; keeping existing template", id);
        return;
    }

    border.setTemplateId(id);
    registerBorderBlockMetadata(border);
    auto [insertedIt, _] = border_templates_.emplace(id, std::move(border));
    const BorderBlock &stored = insertedIt->second;

    auto borderBrush = std::make_unique<BorderBrush>(id, *this);
    bool hasAnyItem = false;
    for (size_t index = 1; index < BorderBlock::kEdgeTypeCount; ++index) {
        const auto edge = static_cast<EdgeType>(index);
        for (const auto &[itemId, chance] : stored.getItems(edge)) {
            if (itemId == 0 || itemId > std::numeric_limits<uint16_t>::max()) {
                continue;
            }
            borderBrush->addAlignedItem(edge, static_cast<uint16_t>(itemId),
                                        chance);
            hasAnyItem = true;
        }
    }
    if (hasAnyItem) {
        if (const uint16_t firstId = asUint16OrZero(stored.getFirstItemId());
            firstId != 0) {
            borderBrush->setFirstInsertedItemId(firstId);
        }
        BorderBrush *rawPtr = borderBrush.get();
        addBrush(std::move(borderBrush));
        border_brushes_by_id_[id] = rawPtr;
    }
}

void BrushRegistry::registerBorderBlockMetadata(const BorderBlock &border) {
    const auto groundEquivalent = asUint16OrZero(border.getGroundEquivalent());
    for (size_t index = 0; index < BorderBlock::kEdgeTypeCount; ++index) {
        const auto edge = static_cast<EdgeType>(index);
        if (!border.hasItemsFor(edge)) {
            continue;
        }

        for (const auto &[itemId, _] : border.getItems(edge)) {
            if (itemId == 0 || itemId > std::numeric_limits<uint16_t>::max()) {
                continue;
            }

            registerBorderItemMetadata(
                static_cast<uint16_t>(itemId),
                BorderItemMetadata{
                    .group = border.getGroup(),
                    .alignment = edge,
                    .groundEquivalent = groundEquivalent,
                    .isOptional = border.isOptional(),
                    .primaryTemplateId = border.getTemplateId()});
        }
    }
}

void BrushRegistry::registerBorderItemMetadata(uint16_t itemId,
                                               BorderItemMetadata metadata) {
    if (itemId == 0) {
        return;
    }
    invalidateBorderItemCache(itemId);

    auto [it, inserted] =
        border_item_metadata_.try_emplace(itemId, metadata);
    if (inserted) {
        return;
    }

    const bool sameOrUnassignedTemplate =
        it->second.primaryTemplateId == 0 ||
        metadata.primaryTemplateId == 0 ||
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
    if (it->second.groundEquivalent == 0 &&
        metadata.groundEquivalent != 0) {
        it->second.groundEquivalent = metadata.groundEquivalent;
    } else if (it->second.groundEquivalent != 0 &&
               metadata.groundEquivalent != 0 &&
               it->second.groundEquivalent != metadata.groundEquivalent) {
        spdlog::warn(
            "[BrushRegistry] Border item {} has conflicting ground_equivalent metadata (existing base={}, new base={})",
            itemId, it->second.groundEquivalent, metadata.groundEquivalent);
    }
}

void BrushRegistry::bindGroundEquivalentIds(
    Domain::ItemDefinitionStore &store) const {
    for (const auto &[itemId, metadata] : border_item_metadata_) {
        if (itemId == 0 || metadata.groundEquivalent == 0) {
            continue;
        }
        const auto *itemType = store.getItemTypeByServerId(itemId);
        if (!itemType || !itemType->isGround()) {
            continue;
        }
        if (itemType->border_base_ground_id != 0 &&
            itemType->border_base_ground_id != metadata.groundEquivalent) {
            spdlog::warn(
                "[BrushRegistry] Border item {} has conflicting ground_equivalent binding (existing base={}, new base={})",
                itemId, itemType->border_base_ground_id,
                metadata.groundEquivalent);
            continue;
        }
        if (itemType->border_base_ground_id == metadata.groundEquivalent) {
            continue;
        }
        store.setBorderBaseGroundId(itemId, metadata.groundEquivalent);
    }
}

const BorderBlock* BrushRegistry::getBorderTemplate(uint32_t id) const {
    auto it = border_templates_.find(id);
    return it != border_templates_.end() ? &it->second : nullptr;
}

BorderBrush *BrushRegistry::getBorderBrush(uint32_t borderId) const noexcept {
    const auto it = border_brushes_by_id_.find(borderId);
    return it != border_brushes_by_id_.end() ? it->second : nullptr;
}

std::vector<GroundBrush *> BrushRegistry::getGroundBrushesUsingBorder(
    uint32_t borderId, uint16_t fallbackServerId) const {
    if (borderId == 0 && fallbackServerId == 0) {
        return {};
    }

    std::vector<GroundBrush *> matches;
    for (const auto &[_, brush] : named_brushes_) {
        auto *gb = dynamic_cast<GroundBrush *>(brush.get());
        if (!gb || gb->getName().empty()) {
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
                  const int cmp = Utils::compareIgnoreCaseAscii(a->getName(),
                                                                b->getName());
                  if (cmp != 0) {
                      return cmp < 0;
                  }
                  if (a->getName() != b->getName()) {
                      return a->getName() < b->getName();
                  }
                  return a < b;
              });
    matches.erase(std::unique(matches.begin(), matches.end()), matches.end());
    return matches;
}

const BrushRegistry::BorderItemMetadata *
BrushRegistry::getBorderItemMetadata(uint16_t itemId) const {
    if (const auto it = border_item_metadata_.find(itemId);
        it != border_item_metadata_.end()) {
        return &it->second;
    }
    return nullptr;
}

void BrushRegistry::registerWallHateMeItem(uint16_t itemId) {
    if (itemId != 0) {
        wall_hate_me_items_.insert(itemId);
    }
}

bool BrushRegistry::isWallHateMeItem(uint16_t itemId) const noexcept {
    return wall_hate_me_items_.contains(itemId);
}

bool BrushRegistry::isRegisteredBorderItem(uint16_t itemId) const {
    if (itemId == 0) {
        return false;
    }
    if (registered_border_cache_.size() <= itemId) {
        registered_border_cache_.resize(65536u, 0u);
    }
    const uint8_t cached = registered_border_cache_[itemId];
    if (cached != 0u) {
        return cached == 2u;
    }
    bool found = (getBorderItemMetadata(itemId) != nullptr);
    if (!found) {
        for (const IBrush *brush : getRegisteredBrushesForItem(itemId)) {
            if (brush && brush->getType() == BrushType::Ground &&
                static_cast<const GroundBrush *>(brush)->isBorderItem(itemId)) {
                found = true;
                break;
            }
        }
    }
    registered_border_cache_[itemId] = found ? 2u : 1u;
    return found;
}

bool BrushRegistry::isOptionalBorderItem(uint16_t itemId) const {
    if (itemId == 0) {
        return false;
    }
    if (const auto *meta = getBorderItemMetadata(itemId);
        meta && meta->isOptional) {
        return true;
    }
    for (const IBrush *brush : getRegisteredBrushesForItem(itemId)) {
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

void BrushRegistry::registerDuplicateBrushAlias(const std::string &baseName,
                                                const std::string &aliasName) {
    if (baseName.empty() || aliasName.empty()) return;
    auto &aliases = duplicate_brush_aliases_[normalizeKey(baseName)];
    if (std::find(aliases.begin(), aliases.end(), aliasName) == aliases.end()) {
        aliases.push_back(aliasName);
    }
}

std::vector<std::string>
BrushRegistry::getDuplicateBrushAliases(const std::string &baseName) const {
    const auto it = duplicate_brush_aliases_.find(normalizeKey(baseName));
    return it == duplicate_brush_aliases_.end() ? std::vector<std::string>{}
                                                : it->second;
}

void BrushRegistry::clear() {
    named_brushes_.clear();
    raw_brushes_.clear();
    placeholder_brushes_.clear();
    external_brushes_.clear();
    item_bindings_.clear();
    item_bindings_all_.clear();
    creature_bindings_.clear();
    npc_creature_bindings_.clear();
    border_templates_.clear();
    border_brushes_by_id_.clear();
    border_item_metadata_.clear();
    registered_border_cache_.clear();
    wall_hate_me_items_.clear();
    brush_ids_.clear();
    brushes_by_id_.clear();
    brush_ids_by_name_.clear();
    duplicate_brush_aliases_.clear();
    nextBrushId_ = 1;
    ++brush_mutation_epoch_;
    ++named_brush_epoch_;
    ++brush_clear_epoch_;
}

void BrushRegistry::clearMaterials() {
    const std::vector<IBrush *> preservedExternal = external_brushes_;
    clear();
    for (IBrush *brush : preservedExternal) {
        if (brush) {
            registerExternalBrush(brush);
        }
    }
}

std::vector<IBrush*> BrushRegistry::getAllBrushes() const {
    std::vector<IBrush*> result;
    result.reserve(named_brushes_.size() + raw_brushes_.size() + external_brushes_.size());

    for (const auto& [_, brush] : named_brushes_) {
        result.push_back(brush.get());
    }
    for (const auto& [_, brush] : raw_brushes_) {
        result.push_back(brush.get());
    }
    for (auto *brush : external_brushes_) {
        if (brush) {
            result.push_back(brush);
        }
    }
    return result;
}

std::vector<IBrush *> BrushRegistry::getNamedBrushes() const {
    std::vector<IBrush *> result;
    result.reserve(named_brushes_.size());
    for (const auto &[_, brush] : named_brushes_) {
        if (brush) {
            result.push_back(brush.get());
        }
    }
    return result;
}

void BrushRegistry::registerCreatureBinding(const std::string &creatureName,
                                            IBrush *brush) {
    if (!brush || creatureName.empty()) {
        return;
    }
    const auto *cb = dynamic_cast<const CreatureBrush *>(brush);
    registerCreatureBinding(creatureName, brush, cb && cb->isNpc());
}

void BrushRegistry::registerCreatureBinding(const std::string &creatureName,
                                            IBrush *brush, bool isNpc) {
    if (!brush || creatureName.empty()) {
        return;
    }
    auto &target = isNpc ? npc_creature_bindings_ : creature_bindings_;
    target[normalizeKey(creatureName)] = brush;
}

IBrush *BrushRegistry::getBrushForCreature(
    const std::string &creatureName) const {
    const std::string key = normalizeKey(creatureName);
    if (auto it = creature_bindings_.find(key); it != creature_bindings_.end()) {
        return it->second;
    }
    if (auto it = npc_creature_bindings_.find(key);
        it != npc_creature_bindings_.end()) {
        return it->second;
    }
    return nullptr;
}

IBrush *BrushRegistry::getBrushForCreature(const std::string &creatureName,
                                           bool isNpc) const {
    const auto &target = isNpc ? npc_creature_bindings_ : creature_bindings_;
    auto it = target.find(normalizeKey(creatureName));
    return it != target.end() ? it->second : nullptr;
}

} // namespace MapEditor::Brushes
