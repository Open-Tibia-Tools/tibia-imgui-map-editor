#include "UI/Utils/BrushIndicatorResolver.h"

#include "Brushes/Core/BrushCast.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/FlagBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/SpawnBrush.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"

namespace MapEditor::UI::Utils {

Core::TileIndicatorType
resolveItemIndicator(const Domain::ItemType *type,
                     const Services::ClientDataService *clientData,
                     const Services::TechnicalItemRegistry *techRegistry) noexcept {
  return Services::ClientDataService::classifyTechnicalItem(
      type, clientData, techRegistry);
}

Core::TileIndicatorType
resolveBrushIndicator(const Brushes::IBrush *brush,
                      const Services::ClientDataService *clientData,
                      const Services::TechnicalItemRegistry *techRegistry) noexcept {
  if (!brush) {
    return Core::TileIndicatorType::None;
  }
  using BT = Brushes::BrushType;
  using TI = Core::TileIndicatorType;

  switch (brush->getType()) {
  case BT::Door:
    if (const auto *db = Brushes::asBrush<Brushes::DoorBrush>(brush)) {
      return Brushes::doorTypeToTileIndicator(db->getDoorType());
    }
    return TI::None;
  case BT::Spawn:
    if (const auto *sb = Brushes::asBrush<Brushes::SpawnBrush>(brush);
        sb && sb->isNpcSpawn()) {
      return TI::NpcSpawn;
    }
    return TI::Spawn;
  case BT::House:
    return TI::House;
  case BT::HouseExit:
    return TI::HouseEntry;
  case BT::Waypoint:
    return TI::Waypoint;
  case BT::OptionalBorder:
    return TI::OptionalBorder;
  case BT::Eraser:
    return TI::Eraser;
  case BT::Flag:
    if (const auto *fb = Brushes::asBrush<Brushes::FlagBrush>(brush)) {
      switch (fb->getFlag()) {
      case Domain::TileFlag::ProtectionZone:
        return TI::ZonePZ;
      case Domain::TileFlag::NoPvp:
        return TI::ZoneNoPvP;
      case Domain::TileFlag::NoLogout:
        return TI::ZoneNoLogout;
      case Domain::TileFlag::PvpZone:
        return TI::ZonePvP;
      default:
        break;
      }
    }
    return TI::None;
  case BT::Raw:
    if (const auto *raw = Brushes::asBrush<Brushes::RawBrush>(brush)) {
      const Domain::ItemType *type = raw->getCachedType();
      if (!type && clientData) {
        type = clientData->getItemTypeByServerId(raw->getItemId());
      }
      if (type) {
        return resolveItemIndicator(type, clientData, techRegistry);
      }
      if (techRegistry) {
        return Services::ClientDataService::classifyTechnicalItemId(
            raw->getItemId(), clientData, techRegistry);
      }
    }
    return TI::None;
  default:
    return TI::None;
  }
}

} // namespace MapEditor::UI::Utils
