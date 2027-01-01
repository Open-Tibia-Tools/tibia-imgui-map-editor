#include "BrushPreviewFactory.h"
#include "AutoborderBrushPreviewProvider.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/FlagBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/SpawnBrush.h"
#include "Core/TileIndicatorTypes.h"
#include "CreaturePreviewProvider.h"
#include "DoodadBrushPreviewProvider.h"
#include "DoorBrushPreviewProvider.h"
#include "Domain/FluidColorMap.h"
#include "Domain/IClientDataProvider.h"
#include "IPreviewProvider.h"
#include "PreviewTypes.h"
#include "RawBrushPreviewProvider.h"
#include "Brushes/Core/IBrushSettings.h"
#include "Services/Zones/TileFlagColors.h"
#include "SpawnPreviewProvider.h"
#include "ZoneBrushPreviewProvider.h"
#include <spdlog/spdlog.h>

namespace {

constexpr uint32_t kEraserBrushColor = 0x80FF4444;

constexpr uint32_t packPreviewArgb(const MapEditor::Core::TileIndicatorVisual &v,
                                   uint8_t alpha = 0x80u) noexcept {
  return (static_cast<uint32_t>(alpha) << 24) |
         (static_cast<uint32_t>(v.r) << 16) |
         (static_cast<uint32_t>(v.g) << 8) | static_cast<uint32_t>(v.b);
}

uint32_t flagBrushPreviewColor(MapEditor::Domain::TileFlag flag) noexcept {
  const auto c = MapEditor::Services::Zones::getTileFlagColor(flag);
  return (0x80u << 24) | (static_cast<uint32_t>(c.r) << 16) |
         (static_cast<uint32_t>(c.g) << 8) | static_cast<uint32_t>(c.b);
}

} // namespace

namespace MapEditor::Services::Preview {

bool BrushPreviewFactory::installPreview(
    ::MapEditor::Brushes::IPreviewSession &session,
    const ::MapEditor::Brushes::BrushPreviewRequest &request) {
  return session.installBrushPreview(request);
}

std::unique_ptr<IPreviewProvider>
BrushPreviewFactory::createProvider(
    const ::MapEditor::Brushes::IBrush *brush,
    const ::MapEditor::Brushes::IBrushSettings *settings,
    const Domain::ChunkedMap *map,
    const ::MapEditor::Brushes::BrushRegistry *registry,
    const Domain::IClientDataProvider *clientData) {
  if (!brush) {
    return nullptr;
  }

  switch (brush->getTraits().previewKind) {
  case ::MapEditor::Brushes::CanvasPreviewKind::RawItem: {
    const uint16_t itemId = brush->getPreviewItemId();
    if (itemId == 0) {
      return nullptr;
    }
    uint16_t previewSubtype = 1;
    const Domain::ItemType *type =
        clientData ? clientData->getItemTypeByServerId(itemId) : nullptr;
    std::optional<RawBrushPreviewProvider::PlacedItemTraits> fallbackTraits;
    if (!type && !clientData) {
      if (const auto *rawBrush =
              ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::RawBrush>(
                  brush)) {
        type = rawBrush->getCachedType();
      }
      if (type) {
        fallbackTraits =
            RawBrushPreviewProvider::PlacedItemTraits::fromItemType(*type);
      }
    }
    if (type) {
      if (type->isFluidContainer()) {
        previewSubtype = Domain::LIQUID_NONE;
      } else if (type->isSplash()) {
        previewSubtype = Domain::LIQUID_WATER;
      }
    }
    return std::make_unique<RawBrushPreviewProvider>(
        itemId, previewSubtype, settings, map, registry, clientData,
        fallbackTraits);
  }

  case ::MapEditor::Brushes::CanvasPreviewKind::Creature: {
    const auto *creatureBrush =
        ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::CreatureBrush>(
            brush);
    if (!creatureBrush) {
      return nullptr;
    }
    return std::make_unique<CreaturePreviewProvider>(
        creatureBrush->getName(), settings,
        static_cast<uint8_t>(creatureBrush->getVariation()), creatureBrush,
        map);
  }

  case ::MapEditor::Brushes::CanvasPreviewKind::Spawn: {
    const auto *spawnBrush =
        ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::SpawnBrush>(brush);
    return std::make_unique<SpawnPreviewProvider>(
        settings, map, spawnBrush && spawnBrush->isNpcSpawn());
  }

  case ::MapEditor::Brushes::CanvasPreviewKind::Autoborder:
    return std::make_unique<AutoborderBrushPreviewProvider>(
        brush, settings, map, registry, clientData);

  case ::MapEditor::Brushes::CanvasPreviewKind::Door: {
    const auto *doorBrush =
        ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::DoorBrush>(brush);
    return doorBrush
               ? std::make_unique<DoorBrushPreviewProvider>(doorBrush, settings,
                                                            map)
               : nullptr;
  }

  case ::MapEditor::Brushes::CanvasPreviewKind::Doodad: {
    const auto *doodadBrush =
        ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::DoodadBrush>(brush);
    return doodadBrush
               ? std::make_unique<DoodadBrushPreviewProvider>(*doodadBrush,
                                                              settings, map)
               : nullptr;
  }

  case ::MapEditor::Brushes::CanvasPreviewKind::HouseExit:
    return std::make_unique<ZoneBrushPreviewProvider>(
        0u, settings, true, Core::TileIndicatorType::HouseEntry, brush, map);

  case ::MapEditor::Brushes::CanvasPreviewKind::Flag: {
    const auto *flagBrush =
        ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::FlagBrush>(brush);
    if (!flagBrush) {
      return nullptr;
    }
    return std::make_unique<ZoneBrushPreviewProvider>(
        flagBrushPreviewColor(flagBrush->getFlag()), settings, false,
        Core::TileIndicatorType::None, flagBrush, map);
  }

  case ::MapEditor::Brushes::CanvasPreviewKind::Eraser:
    if (map != nullptr) {
      return std::make_unique<AutoborderBrushPreviewProvider>(
          brush, settings, map, registry, clientData);
    }
    return std::make_unique<ZoneBrushPreviewProvider>(kEraserBrushColor,
                                                      settings);

  case ::MapEditor::Brushes::CanvasPreviewKind::House:
    return std::make_unique<ZoneBrushPreviewProvider>(
        packPreviewArgb(
            Core::getTileIndicatorVisual(Core::TileIndicatorType::House)),
        settings, false, Core::TileIndicatorType::None, brush, map);

  case ::MapEditor::Brushes::CanvasPreviewKind::Waypoint:
    return std::make_unique<ZoneBrushPreviewProvider>(
        0u, settings, true, Core::TileIndicatorType::Waypoint, brush, map);

  case ::MapEditor::Brushes::CanvasPreviewKind::TownTemple:
    return std::make_unique<ZoneBrushPreviewProvider>(
        0u, settings, true, Core::TileIndicatorType::TownTemple, brush, map);

  case ::MapEditor::Brushes::CanvasPreviewKind::Zone:
    return std::make_unique<ZoneBrushPreviewProvider>(
        kEraserBrushColor, settings, false, Core::TileIndicatorType::None,
        brush, map);

  case ::MapEditor::Brushes::CanvasPreviewKind::None:
  default:
    spdlog::debug("[BrushPreviewFactory] No preview provider for brush: {}",
                  brush->getName());
    return nullptr;
  }
}

} // namespace MapEditor::Services::Preview
