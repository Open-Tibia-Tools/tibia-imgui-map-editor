#include "UI/Helpers/AllItemsModel.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Domain/ItemType.h"
#include "IO/ISpriteSource.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "Utils/AsciiStringUtils.h"

#include <array>
#include <charconv>
#include <format>
#include <limits>

namespace MapEditor::UI {
namespace {

bool hasMeaningfulItemName(const Domain::ItemType &item) {
  if (item.name.empty()) {
    return false;
  }
  if (item.name == std::format("Item {}", item.server_id)) {
    return false;
  }
  return true;
}

bool isBarePlaceholderMetadata(const Domain::ItemType &item) {
  if (item.group != Domain::ItemGroup::None ||
      item.item_type != Domain::ItemTypeEnum::None) {
    return false;
  }
  if ((item.flags & ~Domain::ItemFlag::Moveable) != Domain::ItemFlag::None) {
    return false;
  }
  if (item.speed != 0 || item.ground_speed != 0 ||
      item.always_on_top_order != 0 || item.light_level != 0 ||
      item.minimap_color != 0 || item.elevation != 0) {
    return false;
  }
  if (item.volume != 0 || item.maxTextLen != 0 || item.rotateTo != 0 ||
      item.charges != 0 || item.wareId != 0 || item.disguise_target != 0 ||
      item.border_base_ground_id != 0) {
    return false;
  }
  if (item.weight != 0.0f || item.armor != 0 || item.defense != 0 ||
      item.attack != 0 || item.shootRange != 0) {
    return false;
  }
  if (item.slot_position != Domain::SlotPosition::None ||
      item.weapon_type != Domain::WeaponType::None) {
    return false;
  }
  if (item.floor_change || item.floor_change_down || item.floor_change_north ||
      item.floor_change_south || item.floor_change_east ||
      item.floor_change_west || item.floor_change_north_ex ||
      item.floor_change_south_ex || item.floor_change_east_ex ||
      item.floor_change_west_ex) {
    return false;
  }
  if (item.decay_target_known || item.decayDuration != 0 ||
      item.extra_chargeable || item.locked_door) {
    return false;
  }
  if (!item.description.empty() || !item.ammoType.empty()) {
    return false;
  }
  return !hasMeaningfulItemName(item);
}

bool hasAnyNonZeroSpriteId(const Domain::ItemType &item) noexcept {
  for (const uint32_t sid : item.sprite_ids) {
    if (sid != 0u) {
      return true;
    }
  }
  return false;
}

bool matchesWildcardToken(std::string_view token, std::string_view lowerName,
                          uint16_t serverId, uint32_t clientId) {
  if (token.empty()) {
    return true;
  }
  const bool prefixWild = token.starts_with('*');
  const bool suffixWild = token.ends_with('*') && token.size() > 1;
  std::string_view core = token;
  if (prefixWild) core.remove_prefix(1);
  if (suffixWild && !core.empty()) core.remove_suffix(1);
  if (core.empty()) {
    return true;
  }

  uint32_t num = 0;
  const auto res = std::from_chars(core.data(), core.data() + core.size(), num);
  if (res.ec == std::errc{} && res.ptr == core.data() + core.size()) {
    if (serverId == num || clientId == num) {
      return true;
    }
    if (prefixWild || suffixWild) {
      std::array<char, 16> sBuf{};
      std::array<char, 16> cBuf{};
      const auto sRes =
          std::to_chars(sBuf.data(), sBuf.data() + sBuf.size(), serverId);
      const auto cRes =
          std::to_chars(cBuf.data(), cBuf.data() + cBuf.size(), clientId);
      const std::string_view sSv(sBuf.data(),
                                 static_cast<size_t>(sRes.ptr - sBuf.data()));
      const std::string_view cSv(cBuf.data(),
                                 static_cast<size_t>(cRes.ptr - cBuf.data()));
      auto matchId = [&](std::string_view idSv) {
        if (prefixWild && suffixWild) return idSv.find(core) != std::string_view::npos;
        if (suffixWild) return idSv.starts_with(core);
        return idSv.ends_with(core);
      };
      if (matchId(sSv) || matchId(cSv)) {
        return true;
      }
    }
  }
  return lowerName.find(core) != std::string_view::npos;
}

} // namespace

bool isAllItemsCatalogCandidate(const Domain::ItemType &item) noexcept {
  if (item.server_id < 100u ||
      item.server_id > std::numeric_limits<uint16_t>::max()) {
    return false;
  }
  if (item.client_id == 0u) {
    return false;
  }
  if (item.group == Domain::ItemGroup::Deprecated ||
      item.group == Domain::ItemGroup::Charges) {
    return false;
  }
  return true;
}

EmptyPlaceholderState classifyEmptyPlaceholderMetadata(
    const Domain::ItemType &item,
    const Services::ClientDataService *clientData,
    const Services::TechnicalItemRegistry *technicalItems,
    const Brushes::BrushRegistry *brushRegistry) noexcept {
  if (!isBarePlaceholderMetadata(item)) {
    return EmptyPlaceholderState::NotEmpty;
  }
  if (Utils::resolveItemIndicator(&item, clientData, technicalItems) !=
      Core::TileIndicatorType::None) {
    return EmptyPlaceholderState::NotEmpty;
  }
  if (brushRegistry) {
    const uint16_t sid = static_cast<uint16_t>(item.server_id);
    for (const auto *brush : brushRegistry->getRegisteredBrushesForItem(sid)) {
      if (brush && brush->getType() != Brushes::BrushType::Raw) {
        return EmptyPlaceholderState::NotEmpty;
      }
    }
  }
  return hasAnyNonZeroSpriteId(item)
             ? EmptyPlaceholderState::PendingSpriteCheck
             : EmptyPlaceholderState::Empty;
}

bool hasAnyVisibleSprite(
    const Domain::ItemType &item, IO::ISpriteSource *spriteSource,
    std::unordered_map<uint32_t, bool> &spriteVisibleCache) {
  if (item.sprite_ids.empty()) {
    return false;
  }
  for (const uint32_t sid : item.sprite_ids) {
    if (sid == 0u) {
      continue;
    }
    if (!spriteSource) {
      return true;
    }
    const auto [it, inserted] = spriteVisibleCache.try_emplace(sid, false);
    if (inserted) {
      it->second = spriteSource->hasVisiblePixels(sid);
    }
    if (it->second) {
      return true;
    }
  }
  return false;
}

bool matchesAllItemsQuery(std::string_view query, std::string_view lowerName,
                          uint16_t serverId, uint32_t clientId) {
  size_t pos = 0;
  while (pos < query.size()) {
    while (pos < query.size() && MapEditor::Utils::isAsciiSpace(query[pos])) {
      ++pos;
    }
    if (pos >= query.size()) {
      break;
    }
    size_t end = pos;
    while (end < query.size() && !MapEditor::Utils::isAsciiSpace(query[end])) {
      ++end;
    }
    if (!matchesWildcardToken(query.substr(pos, end - pos), lowerName, serverId,
                              clientId)) {
      return false;
    }
    pos = end;
  }
  return true;
}

} // namespace MapEditor::UI
