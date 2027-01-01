#pragma once

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Domain/IClientDataProvider.h"
#include "Utils/AsciiStringUtils.h"
#include <cstdint>
#include <string_view>

namespace MapEditor::Services::Map {

struct GroundVisualMatchOptions {
  bool checkVisual = true;
  bool checkName = true;
  bool allowSpriteFallback = true;
};

struct GroundBrushVisualLookupQuery {
  uint32_t clientId = 0;
  uint32_t firstSpriteId = 0;
  std::string_view itemName;
  const Brushes::GroundBrush *excludeBrush = nullptr;
  bool allowNameMatch = true;
  bool allowScanAll = true;
};

struct GroundBrushVisualLookupResult {
  const Brushes::GroundBrush *brush = nullptr;
  bool matchedVisualOnly = false;
};

[[nodiscard]] inline const Domain::ItemType *
lookupItemType(const Domain::Item *item,
               const Domain::IClientDataProvider *clientData) noexcept {
  if (!item) {
    return nullptr;
  }
  if (const auto *cached = item->getType()) {
    return cached;
  }
  return clientData ? clientData->getItemTypeByServerId(item->getServerId())
                    : nullptr;
}

[[nodiscard]] inline bool groundBrushMatchesVisualOrName(
    const Brushes::GroundBrush *gb, uint32_t clientId, uint32_t firstSpriteId,
    std::string_view name, const Domain::IClientDataProvider *clientData,
    GroundVisualMatchOptions options = {}) {
  if (!gb || !clientData) {
    return false;
  }
  bool hasDrawable = false;
  auto pass = [&](bool allowZero) {
    for (const auto &[id, chance] : gb->getGroundItems()) {
      if (!allowZero && chance == 0) {
        continue;
      }
      if (chance > 0) {
        hasDrawable = true;
      }
      const auto *def = clientData->getItemTypeByServerId(id);
      if (!def) {
        continue;
      }
      if (options.checkVisual &&
          ((clientId != 0 && def->client_id == clientId) ||
           (options.allowSpriteFallback && firstSpriteId != 0 &&
            def->getFirstSpriteId() == firstSpriteId))) {
        return true;
      }
      if (options.checkName && !name.empty() &&
          Utils::equalsIgnoreCaseAscii(def->name, name)) {
        return true;
      }
    }
    return false;
  };
  return pass(false) || (!hasDrawable && pass(true));
}

[[nodiscard]] inline bool
isOwnedByOtherGroundBrush(const Brushes::BrushRegistry *registry, uint16_t sid,
                          const Brushes::GroundBrush *targetGb) {
  if (!registry) {
    return false;
  }
  for (const Brushes::IBrush *b : registry->getRegisteredBrushesForItem(sid)) {
    if (b == targetGb) {
      continue;
    }
    const auto *gb = Brushes::asBrush<Brushes::GroundBrush>(b);
    if (!gb) {
      continue;
    }
    if (gb->isBorderItem(sid)) {
      return true;
    }
    for (const auto &[gid, chance] : gb->getGroundItems()) {
      if (gid == sid && chance > 0) {
        return true;
      }
    }
  }
  return false;
}

[[nodiscard]] inline GroundBrushVisualLookupResult
findMatchingGroundBrushByVisualOrName(
    const Domain::ChunkedMap &map, const Domain::Position &pos,
    const Brushes::BrushRegistry *registry, const Domain::IClientDataProvider *clientData,
    const GroundBrushVisualLookupQuery &query) {
  if (!registry || !clientData) {
    return {};
  }
  const bool hasVisual = query.clientId != 0 || query.firstSpriteId != 0;
  const bool hasName = query.allowNameMatch && !query.itemName.empty();
  if (!hasVisual && !hasName) {
    return {};
  }

  auto matches = [&](const Brushes::GroundBrush *gb, bool checkVisual,
                     bool checkName) {
    return gb && gb != query.excludeBrush &&
           groundBrushMatchesVisualOrName(
               gb, query.clientId, query.firstSpriteId, query.itemName,
               clientData,
               {.checkVisual = checkVisual, .checkName = checkName});
  };
  auto scanNeighbors = [&](bool checkVisual,
                           bool checkName) -> const Brushes::GroundBrush * {
    for (int32_t dy = -1; dy <= 1; ++dy) {
      for (int32_t dx = -1; dx <= 1; ++dx) {
        if (dx == 0 && dy == 0) {
          continue;
        }
        const Domain::Tile *nb = map.getTile(pos.x + dx, pos.y + dy, pos.z);
        if (!nb) {
          continue;
        }
        if (const auto *gb =
                Brushes::GroundBrush::resolveGroundBrush(*registry, *nb);
            matches(gb, checkVisual, checkName)) {
          return gb;
        }
      }
    }
    return nullptr;
  };
  auto scanAll = [&](bool checkVisual,
                     bool checkName) -> const Brushes::GroundBrush * {
    for (const Brushes::IBrush *brush : registry->getAllBrushes()) {
      if (const auto *gb = Brushes::asBrush<Brushes::GroundBrush>(brush);
          matches(gb, checkVisual, checkName)) {
        return gb;
      }
    }
    return nullptr;
  };

  if (hasVisual) {
    const Brushes::GroundBrush *gb = scanNeighbors(true, false);
    if (!gb && query.allowScanAll) {
      gb = scanAll(true, false);
    }
    if (gb) {
      const bool alsoMatchesName = hasName && matches(gb, false, true);
      return {.brush = gb, .matchedVisualOnly = !alsoMatchesName};
    }
  }
  if (hasName) {
    if (const auto *gb = scanNeighbors(false, true)) {
      return {.brush = gb, .matchedVisualOnly = false};
    }
    if (query.allowScanAll) {
      if (const auto *gb = scanAll(false, true)) {
        return {.brush = gb, .matchedVisualOnly = false};
      }
    }
  }
  return {};
}

} // namespace MapEditor::Services::Map
