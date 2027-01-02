#pragma once

#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/FlagBrush.h"
#include "Brushes/Types/HouseBrush.h"
#include "Brushes/Types/HouseExitBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Brushes/Types/SpawnBrush.h"
#include "Brushes/Types/TownTempleBrush.h"
#include "Brushes/Types/WaypointBrush.h"
#include "Brushes/Types/ZoneBrush.h"
#include "Domain/Tile.h"
#include <memory>
#include <type_traits>

namespace MapEditor::Domain {
class ChunkedMap;
class ZoneToolRegistry;
struct MapBrushSessionState;
struct Position;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::Brushes {

class BrushRegistry;
class IBrush;
class IBrushSettings;

/**
 * Owns the built-in non-registry tool brushes (Spawn, Flags, Eraser, House,
 * HouseExit, Waypoint, TownTemple, Zone, OptionalBorder) plus the 8 DoorBrush
 * instances bound to the active BrushRegistry.
 */
class BuiltinBrushSet {
public:
  BuiltinBrushSet() noexcept = default;
  ~BuiltinBrushSet() = default;

  BuiltinBrushSet(const BuiltinBrushSet &) = delete;
  BuiltinBrushSet &operator=(const BuiltinBrushSet &) = delete;

  void bindRegistry(BrushRegistry *previousRegistry,
                    BrushRegistry *newRegistry);
  void detachFromRegistry(BrushRegistry *registry);
  void resetDoorBrushes() noexcept;
  void onRegistryDestroyed() noexcept;

  void setBrushSettingsService(IBrushSettings *service) noexcept;
  void setZoneToolRegistry(Domain::ZoneToolRegistry *registry);
  void syncEraserContext(const BrushRegistry *registry,
                         const IBrushSettings *settings);

  [[nodiscard]] bool owns(const IBrush *brush) const noexcept;
  [[nodiscard]] IBrush *findMutable(const IBrush *brush) noexcept;
  [[nodiscard]] DoorBrush *getDoorBrushForType(DoorType type) noexcept;
  [[nodiscard]] const DoorBrush *
  getDoorBrushForType(DoorType type) const noexcept;
  [[nodiscard]] FlagBrush *getFlagBrush(Domain::TileFlag flag) noexcept;
  [[nodiscard]] const FlagBrush *
  getFlagBrush(Domain::TileFlag flag) const noexcept;

  void resetMapScopedValues();
  void saveMapScopedState(const IBrush *activeBrush,
                          const Domain::ChunkedMap *map,
                          Domain::MapBrushSessionState &out) const;
  [[nodiscard]] IBrush *
  restoreMapScopedValues(const Domain::MapBrushSessionState &state,
                         const Domain::ChunkedMap *map);
  void recordSpecialBrushHistoryBefore(Domain::ChunkedMap &map,
                                       Domain::History::HistoryManager &history,
                                       const IBrush *brush,
                                       const Domain::Position &pos,
                                       bool eraseMode) const;

  // Built-in brush accessors
  [[nodiscard]] SpawnBrush *spawn() noexcept { return &spawnBrush_; }
  [[nodiscard]] const SpawnBrush *spawn() const noexcept { return &spawnBrush_; }
  [[nodiscard]] SpawnBrush *npcSpawn() noexcept { return &npcSpawnBrush_; }
  [[nodiscard]] const SpawnBrush *npcSpawn() const noexcept {
    return &npcSpawnBrush_;
  }
  [[nodiscard]] FlagBrush *pz() noexcept { return &pzBrush_; }
  [[nodiscard]] const FlagBrush *pz() const noexcept { return &pzBrush_; }
  [[nodiscard]] FlagBrush *noPvp() noexcept { return &noPvpBrush_; }
  [[nodiscard]] const FlagBrush *noPvp() const noexcept { return &noPvpBrush_; }
  [[nodiscard]] FlagBrush *noLogout() noexcept { return &noLogoutBrush_; }
  [[nodiscard]] const FlagBrush *noLogout() const noexcept {
    return &noLogoutBrush_;
  }
  [[nodiscard]] FlagBrush *pvpZone() noexcept { return &pvpZoneBrush_; }
  [[nodiscard]] const FlagBrush *pvpZone() const noexcept {
    return &pvpZoneBrush_;
  }
  [[nodiscard]] EraserBrush *eraser() noexcept { return &eraserBrush_; }
  [[nodiscard]] const EraserBrush *eraser() const noexcept {
    return &eraserBrush_;
  }
  [[nodiscard]] HouseBrush *house() noexcept { return &houseBrush_; }
  [[nodiscard]] const HouseBrush *house() const noexcept { return &houseBrush_; }
  [[nodiscard]] HouseExitBrush *houseExit() noexcept { return &houseExitBrush_; }
  [[nodiscard]] const HouseExitBrush *houseExit() const noexcept {
    return &houseExitBrush_;
  }
  [[nodiscard]] WaypointBrush *waypoint() noexcept { return &waypointBrush_; }
  [[nodiscard]] const WaypointBrush *waypoint() const noexcept {
    return &waypointBrush_;
  }
  [[nodiscard]] TownTempleBrush *townTemple() noexcept {
    return &townTempleBrush_;
  }
  [[nodiscard]] const TownTempleBrush *townTemple() const noexcept {
    return &townTempleBrush_;
  }
  [[nodiscard]] ZoneBrush *zone() noexcept { return &zoneBrush_; }
  [[nodiscard]] const ZoneBrush *zone() const noexcept { return &zoneBrush_; }
  [[nodiscard]] OptionalBorderBrush *optionalBorder() noexcept {
    return &optionalBorderBrush_;
  }
  [[nodiscard]] const OptionalBorderBrush *optionalBorder() const noexcept {
    return &optionalBorderBrush_;
  }

  [[nodiscard]] DoorBrush *normalDoor() noexcept {
    return normalDoorBrush_.get();
  }
  [[nodiscard]] const DoorBrush *normalDoor() const noexcept {
    return normalDoorBrush_.get();
  }
  [[nodiscard]] DoorBrush *normalAltDoor() noexcept {
    return normalAltDoorBrush_.get();
  }
  [[nodiscard]] const DoorBrush *normalAltDoor() const noexcept {
    return normalAltDoorBrush_.get();
  }
  [[nodiscard]] DoorBrush *lockedDoor() noexcept {
    return lockedDoorBrush_.get();
  }
  [[nodiscard]] const DoorBrush *lockedDoor() const noexcept {
    return lockedDoorBrush_.get();
  }
  [[nodiscard]] DoorBrush *questDoor() noexcept {
    return questDoorBrush_.get();
  }
  [[nodiscard]] const DoorBrush *questDoor() const noexcept {
    return questDoorBrush_.get();
  }
  [[nodiscard]] DoorBrush *magicDoor() noexcept {
    return magicDoorBrush_.get();
  }
  [[nodiscard]] const DoorBrush *magicDoor() const noexcept {
    return magicDoorBrush_.get();
  }
  [[nodiscard]] DoorBrush *archway() noexcept { return archwayBrush_.get(); }
  [[nodiscard]] const DoorBrush *archway() const noexcept {
    return archwayBrush_.get();
  }
  [[nodiscard]] DoorBrush *window() noexcept { return windowBrush_.get(); }
  [[nodiscard]] const DoorBrush *window() const noexcept {
    return windowBrush_.get();
  }
  [[nodiscard]] DoorBrush *hatchWindow() noexcept {
    return hatchWindowBrush_.get();
  }
  [[nodiscard]] const DoorBrush *hatchWindow() const noexcept {
    return hatchWindowBrush_.get();
  }

private:
  template <typename Self>
  [[nodiscard]] static auto getDoorBrushForTypeImpl(Self &self,
                                                    DoorType type) noexcept
      -> std::conditional_t<std::is_const_v<Self>, const DoorBrush *,
                            DoorBrush *> {
    switch (type) {
    case DoorType::Normal:
      return self.normalDoorBrush_.get();
    case DoorType::NormalAlt:
      return self.normalAltDoorBrush_ ? self.normalAltDoorBrush_.get()
                                      : self.normalDoorBrush_.get();
    case DoorType::Locked:
      return self.lockedDoorBrush_.get();
    case DoorType::Quest:
      return self.questDoorBrush_.get();
    case DoorType::Magic:
      return self.magicDoorBrush_.get();
    case DoorType::Archway:
      return self.archwayBrush_.get();
    case DoorType::Window:
      return self.windowBrush_.get();
    case DoorType::HatchWindow:
      return self.hatchWindowBrush_ ? self.hatchWindowBrush_.get()
                                    : self.windowBrush_.get();
    case DoorType::Undefined:
      return nullptr;
    }
    return nullptr;
  }

  template <typename Self>
  [[nodiscard]] static auto getFlagBrushImpl(Self &self,
                                             Domain::TileFlag flag) noexcept
      -> std::conditional_t<std::is_const_v<Self>, const FlagBrush *,
                            FlagBrush *> {
    switch (flag) {
    case Domain::TileFlag::ProtectionZone:
      return &self.pzBrush_;
    case Domain::TileFlag::NoPvp:
      return &self.noPvpBrush_;
    case Domain::TileFlag::NoLogout:
      return &self.noLogoutBrush_;
    case Domain::TileFlag::PvpZone:
      return &self.pvpZoneBrush_;
    case Domain::TileFlag::Deprecated:
    case Domain::TileFlag::Refresh:
    case Domain::TileFlag::None:
      return nullptr;
    }
    return nullptr;
  }
  template <typename Self, typename Fn>
  static void forEachBuiltinImpl(Self &self, Fn &&fn) {
    using Ptr =
        std::conditional_t<std::is_const_v<Self>, const IBrush *, IBrush *>;
    for (Ptr brush : {static_cast<Ptr>(&self.spawnBrush_),
                      static_cast<Ptr>(&self.npcSpawnBrush_),
                      static_cast<Ptr>(&self.pzBrush_),
                      static_cast<Ptr>(&self.noPvpBrush_),
                      static_cast<Ptr>(&self.noLogoutBrush_),
                      static_cast<Ptr>(&self.pvpZoneBrush_),
                      static_cast<Ptr>(&self.eraserBrush_),
                      static_cast<Ptr>(&self.houseBrush_),
                      static_cast<Ptr>(&self.houseExitBrush_),
                      static_cast<Ptr>(&self.waypointBrush_),
                      static_cast<Ptr>(&self.townTempleBrush_),
                      static_cast<Ptr>(&self.zoneBrush_),
                      static_cast<Ptr>(&self.optionalBorderBrush_),
                      static_cast<Ptr>(self.normalDoorBrush_.get()),
                      static_cast<Ptr>(self.normalAltDoorBrush_.get()),
                      static_cast<Ptr>(self.lockedDoorBrush_.get()),
                      static_cast<Ptr>(self.questDoorBrush_.get()),
                      static_cast<Ptr>(self.magicDoorBrush_.get()),
                      static_cast<Ptr>(self.archwayBrush_.get()),
                      static_cast<Ptr>(self.windowBrush_.get()),
                      static_cast<Ptr>(self.hatchWindowBrush_.get())}) {
      if (brush) {
        fn(brush);
      }
    }
  }

  void forEachBuiltin(auto &&fn) { forEachBuiltinImpl(*this, fn); }
  void forEachBuiltin(auto &&fn) const { forEachBuiltinImpl(*this, fn); }

  SpawnBrush spawnBrush_{Domain::SpawnKind::Monster};
  SpawnBrush npcSpawnBrush_{Domain::SpawnKind::Npc};
  FlagBrush pzBrush_{Domain::TileFlag::ProtectionZone, "PZ"};
  FlagBrush noPvpBrush_{Domain::TileFlag::NoPvp, "NoPvP"};
  FlagBrush noLogoutBrush_{Domain::TileFlag::NoLogout, "NoLogout"};
  FlagBrush pvpZoneBrush_{Domain::TileFlag::PvpZone, "PvPZone"};
  EraserBrush eraserBrush_;
  HouseBrush houseBrush_;
  HouseExitBrush houseExitBrush_;
  WaypointBrush waypointBrush_;
  TownTempleBrush townTempleBrush_;
  ZoneBrush zoneBrush_;
  OptionalBorderBrush optionalBorderBrush_;
  std::unique_ptr<DoorBrush> normalDoorBrush_;
  std::unique_ptr<DoorBrush> normalAltDoorBrush_;
  std::unique_ptr<DoorBrush> lockedDoorBrush_;
  std::unique_ptr<DoorBrush> questDoorBrush_;
  std::unique_ptr<DoorBrush> magicDoorBrush_;
  std::unique_ptr<DoorBrush> archwayBrush_;
  std::unique_ptr<DoorBrush> windowBrush_;
  std::unique_ptr<DoorBrush> hatchWindowBrush_;
};

} // namespace MapEditor::Brushes
