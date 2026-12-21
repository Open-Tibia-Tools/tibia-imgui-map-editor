#include "BrushPreviewFactory.h"
#include "AutoborderBrushPreviewProvider.h"
#include "MultiItemBrushPreviewProvider.h"
#include "PreviewTypes.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/FlagBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/HouseBrush.h"
#include "Brushes/Types/HouseExitBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/SpawnBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WaypointBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "CreaturePreviewProvider.h"
#include "DoodadBrushPreviewProvider.h"
#include "DoorBrushPreviewProvider.h"
#include "Domain/FluidColorMap.h"
#include "IPreviewProvider.h"
#include "RawBrushPreviewProvider.h"
#include "Services/ClientDataService.h"
#include "SpawnPreviewProvider.h"
#include "ZoneBrushPreviewProvider.h"
#include <spdlog/spdlog.h>

namespace {

constexpr uint32_t kOptionalBorderColor = 0x80D7C45A;
constexpr uint32_t kHouseExitColor = 0x80FFAA44;
constexpr uint32_t kFlagBrushColor = 0x80FFFF00;
constexpr uint32_t kEraserBrushColor = 0x80FF4444;
constexpr uint32_t kHouseBrushColor = 0x804488FF;
constexpr uint32_t kWaypointBrushColor = 0x8044FF44;

} // namespace

namespace MapEditor::Services::Preview {

std::unique_ptr<IPreviewProvider>
BrushPreviewFactory::createProvider(
    const Brushes::IBrush *brush, const BrushSettingsService *settings,
    const Domain::ChunkedMap *map, const Brushes::BrushRegistry *registry,
    const ClientDataService *clientData) {
  if (!brush) {
    return nullptr;
  }

  // RAW Brush -> RawBrushPreviewProvider
  if (auto *rawBrush = dynamic_cast<const Brushes::RawBrush *>(brush)) {
    uint16_t previewSubtype = 1;
    if (clientData) {
      if (const auto *type =
              clientData->getItemTypeByServerId(rawBrush->getItemId())) {
        if (type->isFluidContainer()) {
          previewSubtype = Domain::LIQUID_NONE;
        } else if (type->isSplash()) {
          previewSubtype = Domain::LIQUID_WATER;
        }
      }
    }
    spdlog::debug("[BrushPreviewFactory] Creating RawBrushPreviewProvider for "
                  "item {}",
                  rawBrush->getItemId());
    return std::make_unique<RawBrushPreviewProvider>(
        rawBrush->getItemId(), previewSubtype, settings, map, registry,
        clientData);
  }

  // Creature Brush -> CreaturePreviewProvider
  if (auto *creatureBrush =
          dynamic_cast<const Brushes::CreatureBrush *>(brush)) {
    spdlog::debug(
        "[BrushPreviewFactory] Creating CreaturePreviewProvider for: {}",
        creatureBrush->getName());
    return std::make_unique<CreaturePreviewProvider>(
        creatureBrush->getName(), settings,
        static_cast<uint8_t>(creatureBrush->getVariation()), creatureBrush);
  }

  // Spawn Brush -> SpawnPreviewProvider (shows radius circle)
  if (auto *spawnBrush = dynamic_cast<const Brushes::SpawnBrush *>(brush)) {
    spdlog::debug("[BrushPreviewFactory] Creating SpawnPreviewProvider");
    return std::make_unique<SpawnPreviewProvider>(settings);
  }

  if (auto *groundBrush = dynamic_cast<const Brushes::GroundBrush *>(brush)) {
    (void)groundBrush;
    return std::make_unique<AutoborderBrushPreviewProvider>(
        brush, settings, map, registry, clientData);
  }

  if (auto *wallDecoBrush =
          dynamic_cast<const Brushes::WallDecorationBrush *>(brush)) {
    (void)wallDecoBrush;
    return std::make_unique<AutoborderBrushPreviewProvider>(
        brush, settings, map, registry, clientData);
  }

  if (auto *wallBrush = dynamic_cast<const Brushes::WallBrush *>(brush)) {
    (void)wallBrush;
    return std::make_unique<AutoborderBrushPreviewProvider>(
        brush, settings, map, registry, clientData);
  }

  if (auto *carpetBrush = dynamic_cast<const Brushes::CarpetBrush *>(brush)) {
    (void)carpetBrush;
    return std::make_unique<AutoborderBrushPreviewProvider>(
        brush, settings, map, registry, clientData);
  }

  if (auto *tableBrush = dynamic_cast<const Brushes::TableBrush *>(brush)) {
    (void)tableBrush;
    return std::make_unique<AutoborderBrushPreviewProvider>(
        brush, settings, map, registry, clientData);
  }

  if (auto *doorBrush = dynamic_cast<const Brushes::DoorBrush *>(brush)) {
    return std::make_unique<DoorBrushPreviewProvider>(doorBrush, settings, map);
  }

  if (auto *doodadBrush = dynamic_cast<const Brushes::DoodadBrush *>(brush)) {
    return std::make_unique<DoodadBrushPreviewProvider>(*doodadBrush, settings,
                                                        map);
  }

  if (auto *optionalBrush =
          dynamic_cast<const Brushes::OptionalBorderBrush *>(brush)) {
    (void)optionalBrush;
    return std::make_unique<AutoborderBrushPreviewProvider>(
        brush, settings, map, registry, clientData);
  }

  if (auto *houseExitBrush =
          dynamic_cast<const Brushes::HouseExitBrush *>(brush)) {
    (void)houseExitBrush;
    return std::make_unique<ZoneBrushPreviewProvider>(kHouseExitColor, settings, true);
  }

  // Flag Brush -> ZoneBrushPreviewProvider (yellow for zone flags)
  if (auto *flagBrush = dynamic_cast<const Brushes::FlagBrush *>(brush)) {
    spdlog::debug("[BrushPreviewFactory] Creating ZoneBrushPreviewProvider for "
                  "FlagBrush");
    return std::make_unique<ZoneBrushPreviewProvider>(
        kFlagBrushColor, settings); // Semi-transparent yellow
  }

  // Eraser Brush -> ZoneBrushPreviewProvider (red for eraser)
  if (auto *eraserBrush = dynamic_cast<const Brushes::EraserBrush *>(brush)) {
    spdlog::debug("[BrushPreviewFactory] Creating ZoneBrushPreviewProvider for "
                  "EraserBrush");
    return std::make_unique<ZoneBrushPreviewProvider>(
        kEraserBrushColor, settings); // Semi-transparent red
  }

  // House Brush -> ZoneBrushPreviewProvider (blue for houses)
  if (auto *houseBrush = dynamic_cast<const Brushes::HouseBrush *>(brush)) {
    spdlog::debug("[BrushPreviewFactory] Creating ZoneBrushPreviewProvider for "
                  "HouseBrush");
    return std::make_unique<ZoneBrushPreviewProvider>(
        kHouseBrushColor, settings); // Semi-transparent blue
  }

  // Waypoint Brush -> ZoneBrushPreviewProvider (green for waypoints)
  if (auto *waypointBrush =
          dynamic_cast<const Brushes::WaypointBrush *>(brush)) {
    spdlog::debug("[BrushPreviewFactory] Creating ZoneBrushPreviewProvider for "
                  "WaypointBrush");
    return std::make_unique<ZoneBrushPreviewProvider>(
        kWaypointBrushColor, settings, true); // Semi-transparent green
  }

  // Unknown brush type - no preview
  spdlog::debug("[BrushPreviewFactory] No preview provider for brush type: {}",
                brush->getName());
  return nullptr;
}

} // namespace MapEditor::Services::Preview
