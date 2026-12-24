#include "BrushRegistry.h"
#include "Services/ItemFactory.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Types/CreatureBrush.h"
#include "Types/PlaceholderBrush.h"
#include "Types/RawBrush.h"
#include <algorithm>
#include <cctype>
#include <limits>
#include <spdlog/spdlog.h>

namespace MapEditor::Brushes {

BrushRegistry::BrushRegistry() noexcept {
    std::random_device rd;
    rng_.seed(rd());
}

std::string BrushRegistry::normalizeKey(const std::string &value) {
    std::string normalized = value;
    std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return normalized;
}

uint16_t asUint16OrZero(uint32_t value) {
    if (value == 0 || value > std::numeric_limits<uint16_t>::max()) {
        return 0;
    }
    return static_cast<uint16_t>(value);
}

// ========== Brush Management ==========

void BrushRegistry::addBrush(std::unique_ptr<IBrush> brush) {
    if (!brush) return;
    
    std::string name = brush->getName();
    std::string normalizedName = normalizeKey(name);
    if (const auto *incomingCreature = dynamic_cast<const CreatureBrush *>(brush.get())) {
        if (const auto existing = named_brushes_.find(normalizedName);
            existing != named_brushes_.end()) {
            const auto *existingCreature =
                dynamic_cast<const CreatureBrush *>(existing->second.get());
            if (incomingCreature->isNpc() &&
                (!existingCreature || !existingCreature->isNpc())) {
                normalizedName = "npc:" + normalizedName;
            } else if (!incomingCreature->isNpc() && existingCreature &&
                       existingCreature->isNpc()) {
                const std::string npcKey = "npc:" + normalizedName;
                auto existingNode = named_brushes_.extract(existing);
                existingNode.key() = npcKey;
                IBrush *existingPtr = existingNode.mapped().get();
                named_brushes_.insert(std::move(existingNode));
                if (const auto ptrIt = brush_ids_.find(existingPtr);
                    ptrIt != brush_ids_.end()) {
                    brush_ids_by_name_[npcKey] = ptrIt->second;
                }
            }
        }
    }
    BrushId brushId = nextBrushId_++;

    if (const auto idIt = brush_ids_by_name_.find(normalizedName); idIt != brush_ids_by_name_.end()) {
        brushId = idIt->second;
    }

    if (auto existing = named_brushes_.find(normalizedName); existing != named_brushes_.end()) {
        spdlog::warn("[BrushRegistry] Overwriting existing brush with name: {}", name);
        IBrush *oldBrush = existing->second.get();
        if (oldBrush && oldBrush != brush.get()) {
            unregisterAllBindingsForBrush(oldBrush);
        }
        if (const auto ptrIt = brush_ids_.find(oldBrush); ptrIt != brush_ids_.end()) {
            brushId = ptrIt->second;
            brushes_by_id_[brushId] = nullptr;
            brush_ids_.erase(ptrIt);
        }
    }

    auto *brushPtr = brush.get();
    named_brushes_[normalizedName] = std::move(brush);
    brush_ids_[brushPtr] = brushId;
    brushes_by_id_[brushId] = brushPtr;
    brush_ids_by_name_[normalizedName] = brushId;
    ++brush_mutation_epoch_;
}

void BrushRegistry::registerExternalBrush(IBrush *brush) {
    if (!brush) {
        return;
    }

    const auto normalizedName = normalizeKey(brush->getName());
    BrushId brushId = nextBrushId_++;
    if (const auto idIt = brush_ids_by_name_.find(normalizedName); idIt != brush_ids_by_name_.end()) {
        brushId = idIt->second;
    }

    if (const auto ptrIt = brush_ids_.find(brush); ptrIt != brush_ids_.end()) {
        brushes_by_id_[ptrIt->second] = brush;
        auto &idSlot = brush_ids_by_name_[normalizedName];
        if (idSlot != ptrIt->second) {
            idSlot = ptrIt->second;
            ++brush_mutation_epoch_;
        }
        return;
    }

    brush_ids_[brush] = brushId;
    brushes_by_id_[brushId] = brush;
    brush_ids_by_name_[normalizedName] = brushId;

    if (std::find(external_brushes_.begin(), external_brushes_.end(), brush) == external_brushes_.end()) {
        external_brushes_.push_back(brush);
    }
    ++brush_mutation_epoch_;
}

IBrush* BrushRegistry::getBrush(const std::string& name) const {
    const auto normalizedName = normalizeKey(name);
    auto it = named_brushes_.find(normalizedName);
    if (it != named_brushes_.end()) {
        return it->second.get();
    }

    if (const auto placeholderIt = placeholder_brushes_.find(normalizedName);
        placeholderIt != placeholder_brushes_.end()) {
        return placeholderIt->second.get();
    }

    if (const auto idIt = brush_ids_by_name_.find(normalizedName); idIt != brush_ids_by_name_.end()) {
        return getBrushById(idIt->second);
    }
    return nullptr;
}

IBrush* BrushRegistry::getOrCreateRAWBrush(uint16_t itemId) {
    auto it = raw_brushes_.find(itemId);
    if (it != raw_brushes_.end()) {
        return it->second.get();
    }

    const Domain::ItemType* itemType = nullptr;
    if (clientData_) {
        itemType = clientData_->getItemTypeByServerId(itemId);
    }

    auto brush = std::make_unique<RawBrush>(itemId, itemType);
    auto ptr = brush.get();
    raw_brushes_[itemId] = std::move(brush);
    const auto brushId = nextBrushId_++;
    brush_ids_[ptr] = brushId;
    brushes_by_id_[brushId] = ptr;
    brush_ids_by_name_[normalizeKey(ptr->getName())] = brushId;
    registerItemBinding(itemId, ptr);
    ++brush_mutation_epoch_;
    return ptr;
}

void BrushRegistry::setClientDataService(Services::ClientDataService* clientData) {
    clientData_ = clientData;

    for (auto& [itemId, brush] : raw_brushes_) {
        if (auto* rawBrush = dynamic_cast<RawBrush*>(brush.get())) {
            rawBrush->setCachedType(clientData_ ? clientData_->getItemTypeByServerId(itemId) : nullptr);
        }
    }
}

namespace {

int brushBindingPriority(BrushType type) noexcept {
    switch (type) {
    case BrushType::Ground:
    case BrushType::Wall:
    case BrushType::WallDecoration:
    case BrushType::Table:
    case BrushType::Carpet:
    case BrushType::Door:
        return 3;
    case BrushType::Raw:
        return 1;
    default:
        return 2;
    }
}

} // namespace

void BrushRegistry::registerItemBinding(uint16_t itemId, IBrush* brush) {
    if (!brush || itemId == 0) return;
    invalidateBorderItemCache(itemId);
    auto &allBindings = item_bindings_all_[itemId];
    if (std::find(allBindings.begin(), allBindings.end(), brush) == allBindings.end()) {
        allBindings.push_back(brush);
    }

    auto it = item_bindings_.find(itemId);
    if (it == item_bindings_.end() || it->second == nullptr ||
        brushBindingPriority(brush->getType()) >=
            brushBindingPriority(it->second->getType())) {
        item_bindings_[itemId] = brush;
    }
}

void BrushRegistry::unregisterItemBinding(uint16_t itemId, IBrush *brush) {
    if (!brush || itemId == 0) return;
    invalidateBorderItemCache(itemId);
    if (auto allIt = item_bindings_all_.find(itemId);
        allIt != item_bindings_all_.end()) {
        auto &allBindings = allIt->second;
        allBindings.erase(
            std::remove(allBindings.begin(), allBindings.end(), brush),
            allBindings.end());
        if (allBindings.empty()) {
            item_bindings_all_.erase(allIt);
        }
    }

    const auto primaryIt = item_bindings_.find(itemId);
    if (primaryIt == item_bindings_.end() || primaryIt->second != brush) {
        return;
    }

    IBrush *replacement = nullptr;
    if (const auto allIt = item_bindings_all_.find(itemId);
        allIt != item_bindings_all_.end()) {
        const auto &allBindings = allIt->second;
        if (const auto preferred = std::find_if(
                allBindings.begin(), allBindings.end(), [](const IBrush *candidate) {
                    return candidate && candidate->getType() != BrushType::Raw;
                });
            preferred != allBindings.end()) {
            replacement = *preferred;
        } else if (!allBindings.empty()) {
            replacement = allBindings.front();
        }
    }

    if (replacement) {
        primaryIt->second = replacement;
    } else {
        item_bindings_.erase(primaryIt);
    }
}

void BrushRegistry::unregisterAllBindingsForBrush(IBrush *brush) {
    if (!brush) {
        return;
    }

    std::vector<uint16_t> affectedItems;
    for (const auto &[itemId, bindings] : item_bindings_all_) {
        if (std::find(bindings.begin(), bindings.end(), brush) != bindings.end()) {
            affectedItems.push_back(itemId);
        }
    }
    for (const uint16_t itemId : affectedItems) {
        unregisterItemBinding(itemId, brush);
    }

    for (auto it = item_bindings_.begin(); it != item_bindings_.end(); ) {
        if (it->second == brush) {
            it = item_bindings_.erase(it);
        } else {
            ++it;
        }
    }

    for (auto it = creature_bindings_.begin(); it != creature_bindings_.end(); ) {
        if (it->second == brush) {
            it = creature_bindings_.erase(it);
        } else {
            ++it;
        }
    }

    for (auto it = npc_creature_bindings_.begin(); it != npc_creature_bindings_.end(); ) {
        if (it->second == brush) {
            it = npc_creature_bindings_.erase(it);
        } else {
            ++it;
        }
    }

    external_brushes_.erase(
        std::remove(external_brushes_.begin(), external_brushes_.end(), brush),
        external_brushes_.end());
}

IBrush* BrushRegistry::getBrushForItem(uint16_t itemId) const {
    auto it = item_bindings_.find(itemId);
    if (it != item_bindings_.end()) {
        return it->second;
    }

    auto rawIt = raw_brushes_.find(itemId);
    return rawIt != raw_brushes_.end() ? rawIt->second.get() : nullptr;
}

std::vector<IBrush*> BrushRegistry::getBrushesForItem(uint16_t itemId) const {
    if (auto it = item_bindings_all_.find(itemId); it != item_bindings_all_.end()) return it->second;
    if (auto rawIt = raw_brushes_.find(itemId); rawIt != raw_brushes_.end()) return {rawIt->second.get()};
    return {};
}
std::span<IBrush *const> BrushRegistry::getRegisteredBrushesForItem(uint16_t itemId) const noexcept {
    if (auto it = item_bindings_all_.find(itemId); it != item_bindings_all_.end())
        return {it->second.data(), it->second.size()};
    return {};
}

IBrush *BrushRegistry::getOrCreatePlaceholderBrush(const std::string &name) {
    if (name.empty()) {
        return nullptr;
    }

    if (auto *existingBrush = getBrush(name);
        existingBrush && existingBrush->getType() == BrushType::Placeholder) {
        return existingBrush;
    }

    const auto normalizedName = normalizeKey(name);
    if (const auto it = placeholder_brushes_.find(normalizedName);
        it != placeholder_brushes_.end()) {
        return it->second.get();
    }

    auto placeholder = std::make_unique<PlaceholderBrush>(name);
    auto *placeholderPtr = placeholder.get();
    const bool nameTakenByRealBrush =
        brush_ids_by_name_.contains(normalizedName) ||
        getBrush(name) != nullptr;
    const BrushId brushId = nextBrushId_++;
    brush_ids_[placeholderPtr] = brushId;
    brushes_by_id_[brushId] = placeholderPtr;
    if (!nameTakenByRealBrush) {
        brush_ids_by_name_[normalizedName] = brushId;
    }
    placeholder_brushes_[normalizedName] = std::move(placeholder);
    return placeholderPtr;
}

IBrush* BrushRegistry::resolveBrushForTile(const Domain::Tile& tile) const {
    auto pickBestItemBrush = [this](const Domain::Tile& candidateTile) -> IBrush* {
        for (size_t index = candidateTile.getItemCount(); index > 0; --index) {
            const auto* item = candidateTile.getItem(index - 1);
            if (!item) {
                continue;
            }

            if (item->getOwnerBrushId() != InvalidBrushId) {
                if (auto* brush = getBrushById(item->getOwnerBrushId())) {
                    return brush;
                }
            }

            for (auto* brush : getBrushesForItem(item->getServerId())) {
                if (!brush || brush->getType() == BrushType::Raw) {
                    continue;
                }
                return brush;
            }
        }

        for (size_t index = candidateTile.getItemCount(); index > 0; --index) {
            const auto* item = candidateTile.getItem(index - 1);
            if (!item) {
                continue;
            }

            if (auto* brush = getBrushForItem(item->getServerId())) {
                return brush;
            }
        }

        return nullptr;
    };

    if (const auto* creature = tile.getCreature(); creature && tile.getCreatureBrushId() != InvalidBrushId) {
        if (auto* brush = getBrushById(tile.getCreatureBrushId())) {
            return brush;
        }
    }

    if (tile.getSpawnBrushId() != InvalidBrushId) {
        if (auto* brush = getBrushById(tile.getSpawnBrushId())) {
            return brush;
        }
    }

    if (tile.getWaypointBrushId() != InvalidBrushId) {
        if (auto* brush = getBrushById(tile.getWaypointBrushId())) {
            return brush;
        }
    }

    if (tile.getHouseExitBrushId() != InvalidBrushId) {
        if (auto* brush = getBrushById(tile.getHouseExitBrushId())) {
            return brush;
        }
    }

    if (tile.getHouseBrushId() != InvalidBrushId) {
        if (auto* brush = getBrushById(tile.getHouseBrushId())) {
            return brush;
        }
    }

    for (const auto flag : {Domain::TileFlag::ProtectionZone, Domain::TileFlag::NoPvp,
                            Domain::TileFlag::NoLogout, Domain::TileFlag::PvpZone,
                            Domain::TileFlag::Refresh}) {
        if (auto brushId = tile.getZoneBrushId(flag); brushId != InvalidBrushId) {
            if (auto* brush = getBrushById(brushId)) {
                return brush;
            }
        }
    }

    if (tile.hasCreature()) {
        if (const auto* creature = tile.getCreature()) {
            if (auto* brush = getBrushForCreature(creature->name, creature->is_npc)) {
                return brush;
            }
            if (auto* brush = getBrushForCreature(creature->name)) {
                return brush;
            }
        }
    }

    if (auto* brush = pickBestItemBrush(tile)) {
        return brush;
    }

    if (const auto* ground = tile.getGround(); ground && ground->getOwnerBrushId() != InvalidBrushId) {
        if (auto* brush = getBrushById(ground->getOwnerBrushId())) {
            return brush;
        }
    }

    if (const auto* ground = tile.getGround()) {
        if (auto* brush = getBrushForItem(ground->getServerId())) {
            return brush;
        }
    }

    if (tile.getOptionalBorderBrushId() != InvalidBrushId) {
        if (auto* brush = getBrushById(tile.getOptionalBorderBrushId())) {
            return brush;
        }
    }

    return nullptr;
}

BrushId BrushRegistry::getBrushId(const IBrush* brush) const {
    if (!brush) {
        return InvalidBrushId;
    }

    if (const auto it = brush_ids_.find(brush); it != brush_ids_.end()) {
        return it->second;
    }
    return InvalidBrushId;
}

IBrush* BrushRegistry::getBrushById(BrushId brushId) const {
    if (brushId == InvalidBrushId) {
        return nullptr;
    }

    if (const auto it = brushes_by_id_.find(brushId); it != brushes_by_id_.end()) {
        return it->second;
    }
    return nullptr;
}

std::unique_ptr<Domain::Item>
BrushRegistry::createItem(uint16_t itemId,
                          std::optional<uint16_t> subtype) const {
    const auto* itemType =
        clientData_ ? clientData_->getItemTypeByServerId(itemId) : nullptr;
    return Services::ItemFactory::create(itemId, itemType, subtype);
}

} // namespace MapEditor::Brushes
