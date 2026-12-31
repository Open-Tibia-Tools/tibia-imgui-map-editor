#include "UI/Helpers/AllItemsCatalogCache.h"

#include "Brushes/BrushRegistry.h"
#include "Domain/ItemType.h"
#include "IO/ISpriteSource.h"
#include "Services/ClientDataService.h"
#include "Services/TechnicalItemRegistry.h"
#include "UI/Helpers/AllItemsModel.h"
#include "UI/Helpers/RawItemFormatting.h"
#include "Utils/AsciiStringUtils.h"

#include <algorithm>
#include <chrono>
#include <string_view>
#include <utility>

namespace MapEditor::UI {

void AllItemsCatalogCache::clear() noexcept {
  cachedClientData_ = nullptr;
  cachedCatalogEpoch_ = 0u;
  cachedItemCount_ = 0u;
  cachedSpriteSource_ = nullptr;
  cachedTechnicalItems_ = nullptr;
  cachedTechnicalVersion_ = 0u;
  cachedBrushRegistry_ = nullptr;
  cachedNamedEpoch_ = 0u;
  cachedPopulateDisplayMetadata_ = false;
  emptyPlaceholderCount_ = 0u;
  allItems_.clear();
  allItemIds_.clear();
  nonEmptyItemIds_.clear();
  pendingSpriteChecks_.clear();
  pendingSpriteCheckCursor_ = 0u;
  spriteVisibleCache_.clear();
}

void AllItemsCatalogCache::rebuildVisibleIdBuffers() {
  allItemIds_.clear();
  nonEmptyItemIds_.clear();
  allItemIds_.reserve(allItems_.size());
  nonEmptyItemIds_.reserve(allItems_.size() -
                           std::min(emptyPlaceholderCount_, allItems_.size()));
  for (const auto &entry : allItems_) {
    allItemIds_.push_back(entry.serverId);
    if (!entry.isEmptyPlaceholder) {
      nonEmptyItemIds_.push_back(entry.serverId);
    }
  }
}

bool AllItemsCatalogCache::syncSourceIfNeeded(const SourceContext &ctx) {
  const auto *cd = ctx.clientData;
  const uint64_t catalogEpoch = cd ? cd->getCatalogEpoch() : 0u;
  const size_t count = cd ? cd->getItemTypes().size() : 0u;
  IO::ISpriteSource *spriteSource = cd ? cd->getSpriteSource().get() : nullptr;
  const auto *tech = ctx.technicalItems;
  const uint64_t techVersion = tech ? tech->getVersion() : 0u;
  const auto *brushReg = ctx.brushRegistry;
  const uint64_t namedEpoch = brushReg ? brushReg->getNamedBrushEpoch() : 0u;

  if (cd == cachedClientData_ && catalogEpoch == cachedCatalogEpoch_ &&
      count == cachedItemCount_ &&
      spriteSource == cachedSpriteSource_ && tech == cachedTechnicalItems_ &&
      techVersion == cachedTechnicalVersion_ &&
      brushReg == cachedBrushRegistry_ && namedEpoch == cachedNamedEpoch_ &&
      ctx.populateDisplayMetadata == cachedPopulateDisplayMetadata_) {
    return false;
  }

  cachedClientData_ = cd;
  cachedCatalogEpoch_ = catalogEpoch;
  cachedItemCount_ = count;
  cachedSpriteSource_ = spriteSource;
  cachedTechnicalItems_ = tech;
  cachedTechnicalVersion_ = techVersion;
  cachedBrushRegistry_ = brushReg;
  cachedNamedEpoch_ = namedEpoch;
  cachedPopulateDisplayMetadata_ = ctx.populateDisplayMetadata;
  emptyPlaceholderCount_ = 0u;
  allItems_.clear();
  allItemIds_.clear();
  nonEmptyItemIds_.clear();
  pendingSpriteChecks_.clear();
  pendingSpriteCheckCursor_ = 0u;
  spriteVisibleCache_.clear();

  if (!cd) {
    return true;
  }

  const auto &items = cd->getItemTypes();
  allItems_.reserve(items.size());
  for (const auto &item : items) {
    if (!isAllItemsCatalogCandidate(item)) {
      continue;
    }
    ItemEntry entry;
    entry.serverId = static_cast<uint16_t>(item.server_id);
    entry.clientId = item.client_id;
    entry.hasDecay = item.decays();
    const EmptyPlaceholderState state =
        classifyEmptyPlaceholderMetadata(item, cd, tech, brushReg);
    if (state == EmptyPlaceholderState::Empty) {
      entry.isEmptyPlaceholder = true;
      ++emptyPlaceholderCount_;
    } else if (state == EmptyPlaceholderState::PendingSpriteCheck) {
      entry.needsSpriteCheck = true;
    }
    entry.type = &item;
    if (ctx.populateDisplayMetadata) {
      const std::string unprefixedName = formatRawItemNameOnly(entry.type);
      entry.displayName = formatRawDisplayName(entry.serverId, entry.type);
      if (!unprefixedName.empty()) {
        entry.listDisplayName = unprefixedName;
      } else if (const std::string_view trimmedSuffix =
                     MapEditor::Utils::trimAsciiWhitespace(item.editor_suffix);
                 !trimmedSuffix.empty()) {
        entry.listDisplayName = std::string(trimmedSuffix);
      } else {
        entry.listDisplayName = "(unnamed)";
      }
      entry.lowerName = MapEditor::Utils::toLowerAscii(entry.displayName);
      entry.lowerSortName = MapEditor::Utils::toLowerAscii(unprefixedName);
    }
    allItems_.push_back(std::move(entry));
  }

  std::sort(allItems_.begin(), allItems_.end(),
            [](const ItemEntry &a, const ItemEntry &b) {
              return a.serverId < b.serverId;
            });

  for (size_t i = 0u; i < allItems_.size(); ++i) {
    if (allItems_[i].needsSpriteCheck) {
      pendingSpriteChecks_.push_back(i);
    }
  }
  rebuildVisibleIdBuffers();
  return true;
}

bool AllItemsCatalogCache::drainPendingSpriteChecks(
    IO::ISpriteSource *spriteSource, double budgetMs) {
  if (!spriteSource) {
    return false;
  }
  if (pendingSpriteCheckCursor_ >= pendingSpriteChecks_.size()) {
    pendingSpriteChecks_.clear();
    pendingSpriteCheckCursor_ = 0u;
    spriteVisibleCache_.clear();
    return false;
  }

  const auto start = std::chrono::steady_clock::now();
  bool anyMarkedEmpty = false;

  while (pendingSpriteCheckCursor_ < pendingSpriteChecks_.size()) {
    const size_t entryIdx = pendingSpriteChecks_[pendingSpriteCheckCursor_++];
    if (entryIdx < allItems_.size()) {
      auto &entry = allItems_[entryIdx];
      if (entry.needsSpriteCheck && entry.type && !entry.isEmptyPlaceholder) {
        entry.needsSpriteCheck = false;
        if (!hasAnyVisibleSprite(*entry.type, spriteSource,
                                 spriteVisibleCache_)) {
          entry.isEmptyPlaceholder = true;
          ++emptyPlaceholderCount_;
          anyMarkedEmpty = true;
        }
      }
    }

    const double elapsedMs =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start)
            .count();
    if (elapsedMs >= budgetMs) {
      break;
    }
  }

  if (pendingSpriteCheckCursor_ >= pendingSpriteChecks_.size()) {
    pendingSpriteChecks_.clear();
    pendingSpriteCheckCursor_ = 0u;
    spriteVisibleCache_.clear();
  }
  if (anyMarkedEmpty) {
    rebuildVisibleIdBuffers();
  }
  return anyMarkedEmpty;
}

const AllItemsCatalogCache::ItemEntry *
AllItemsCatalogCache::findByServerId(uint16_t serverId) const noexcept {
  const auto it = std::lower_bound(
      allItems_.begin(), allItems_.end(), serverId,
      [](const ItemEntry &entry, uint16_t sid) { return entry.serverId < sid; });
  if (it == allItems_.end() || it->serverId != serverId) {
    return nullptr;
  }
  return &(*it);
}

} // namespace MapEditor::UI
