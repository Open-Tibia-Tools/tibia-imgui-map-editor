#pragma once

#include "Brushes/BrushController.h"
#include "Domain/HotkeyActionIds.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace MapEditor::UI {

enum class BuiltinToolKind : uint8_t {
  PaletteGround,
  PaletteRaw,
  Spawn,
  NpcSpawn,
  ProtectionZone,
  NoPvp,
  NoLogout,
  PvpZone,
  Eraser,
  House,
  Waypoint,
  HouseExit,
  OptionalBorder,
  DoorNormal,
  DoorNormalAlt,
  DoorLocked,
  DoorQuest,
  DoorMagic,
  DoorArchway,
  DoorWindow,
  DoorHatchWindow,
};

struct BuiltinToolDescriptor {
  BuiltinToolKind kind;
  const char *ribbon_icon = nullptr;
  const char *ribbon_label = nullptr;
  const char *ribbon_tooltip = nullptr;
  const char *settings_icon_name = nullptr;
  const char *settings_button_id = nullptr;
  const char *settings_tooltip = nullptr;
  const char *hotkey_action = nullptr;
  const char *palette_target = nullptr;
};

inline constexpr std::array<BuiltinToolDescriptor, 21> kBuiltinToolDescriptors =
    {{
        {BuiltinToolKind::PaletteGround, ICON_FA_PAINTBRUSH, " Ground",
         "Paint ground tiles", nullptr, nullptr, nullptr, nullptr, "Terrain"},
        {BuiltinToolKind::PaletteRaw, ICON_FA_PEN, " Raw",
         "Paint raw items (walls, objects)", nullptr, nullptr, nullptr, nullptr,
         "Raw"},
        {BuiltinToolKind::Spawn, ICON_FA_LOCATION_DOT, " Spawn",
         "Place spawn points", "place_spawn", "##spawn", "Place Spawn"},
        {BuiltinToolKind::NpcSpawn, ICON_FA_USER, " NPC Spawn",
         "Place NPC spawn points (Canary/Crystal)", "place_npc_spawn",
         "##npc_spawn", "Place NPC Spawn"},
        {BuiltinToolKind::ProtectionZone, ICON_FA_SHIELD_HALVED, " PZ",
         "Protection Zone flag (PZ)", "protection_zone", "##protection_zone",
         "Protection Zone"},
        {BuiltinToolKind::NoPvp, ICON_FA_HAND, " NoPvP", "No PvP Zone flag",
         "no_pvp", "##no_pvp", "No PvP Zone"},
        {BuiltinToolKind::NoLogout, ICON_FA_DOOR_CLOSED, " NoLog",
         "No Logout Zone flag", "no_logout", "##no_logout", "No Logout Zone"},
        {BuiltinToolKind::PvpZone, ICON_FA_SKULL, " PvP", "PvP Zone flag",
         "pvp_zone", "##pvp_zone", "PvP Zone"},
        {BuiltinToolKind::Eraser, ICON_FA_ERASER, " Eraser",
         "Eraser - remove items from tiles", "eraser", "##eraser", "Eraser"},
        {BuiltinToolKind::House, ICON_FA_HOUSE, " House",
         "House - assign tiles to houses", nullptr, nullptr, nullptr,
         Domain::Actions::PALETTE_HOUSE, "hardcoded:house"},
        {BuiltinToolKind::Waypoint, ICON_FA_LOCATION_PIN, " Waypoint",
         "Waypoint - place navigation waypoints", nullptr, nullptr, nullptr,
         Domain::Actions::PALETTE_WAYPOINT, "hardcoded:waypoint"},
        {BuiltinToolKind::HouseExit, ICON_FA_RIGHT_FROM_BRACKET, " Exit",
         "House exit - set the selected house entrance tile", nullptr, nullptr,
         nullptr, nullptr, "hardcoded:house"},
        {BuiltinToolKind::OptionalBorder, ICON_FA_BORDER_ALL, " Opt",
         "Optional border tool for grounds with optional overlays",
         "optional_border", "##optional_border", "Optional Border"},
        {BuiltinToolKind::DoorNormal, ICON_FA_DOOR_OPEN, " Door",
         "Normal door brush", "door_normal", "##door_normal", "Normal Door"},
        {BuiltinToolKind::DoorNormalAlt, ICON_FA_DOOR_OPEN, " Alt",
         "Normal Alt door brush", "door_normal_alt", "##door_normal_alt",
         "Normal Alt Door"},
        {BuiltinToolKind::DoorLocked, ICON_FA_KEY, " Locked",
         "Locked door brush", "door_locked", "##door_locked", "Locked Door"},
        {BuiltinToolKind::DoorQuest, ICON_FA_SCROLL, " Quest",
         "Quest door brush", "door_quest", "##door_quest", "Quest Door"},
        {BuiltinToolKind::DoorMagic, ICON_FA_WAND_MAGIC_SPARKLES, " Magic",
         "Magic door brush", "door_magic", "##door_magic", "Magic Door"},
        {BuiltinToolKind::DoorArchway, ICON_FA_ARCHWAY, " Arch",
         "Archway brush", "door_archway", "##door_archway", "Archway"},
        {BuiltinToolKind::DoorWindow, ICON_FA_WINDOW_MAXIMIZE, " Window",
         "Window brush", "window_normal", "##window_normal", "Window"},
        {BuiltinToolKind::DoorHatchWindow, ICON_FA_WINDOW_RESTORE, " Hatch",
         "Hatch window brush", "window_hatch", "##window_hatch",
         "Hatch Window"},
    }};

inline constexpr std::array<BuiltinToolKind, 14> kSettingsStandardToolOrder = {{
    BuiltinToolKind::OptionalBorder,
    BuiltinToolKind::Eraser,
    BuiltinToolKind::ProtectionZone,
    BuiltinToolKind::NoPvp,
    BuiltinToolKind::NoLogout,
    BuiltinToolKind::PvpZone,
    BuiltinToolKind::DoorNormal,
    BuiltinToolKind::DoorLocked,
    BuiltinToolKind::DoorMagic,
    BuiltinToolKind::DoorQuest,
    BuiltinToolKind::DoorNormalAlt,
    BuiltinToolKind::DoorHatchWindow,
    BuiltinToolKind::DoorWindow,
    BuiltinToolKind::DoorArchway,
}};

[[nodiscard]] inline constexpr std::optional<std::size_t>
findBuiltinToolDescriptorIndex(BuiltinToolKind kind) noexcept {
  for (std::size_t i = 0; i < kBuiltinToolDescriptors.size(); ++i) {
    if (kBuiltinToolDescriptors[i].kind == kind) {
      return i;
    }
  }
  return std::nullopt;
}

[[nodiscard]] inline constexpr const BuiltinToolDescriptor *
findBuiltinToolDescriptor(BuiltinToolKind kind) noexcept {
  if (const auto idx = findBuiltinToolDescriptorIndex(kind)) {
    return &kBuiltinToolDescriptors[*idx];
  }
  return nullptr;
}

[[nodiscard]] consteval bool validateSettingsStandardTools() noexcept {
  for (const BuiltinToolKind kind : kSettingsStandardToolOrder) {
    const auto idx = findBuiltinToolDescriptorIndex(kind);
    if (!idx.has_value()) {
      return false;
    }
    const BuiltinToolDescriptor &desc = kBuiltinToolDescriptors[*idx];
    if (desc.settings_icon_name == nullptr ||
        desc.settings_icon_name[0] == '\0' ||
        desc.settings_button_id == nullptr ||
        desc.settings_button_id[0] == '\0' ||
        desc.settings_tooltip == nullptr ||
        desc.settings_tooltip[0] == '\0') {
      return false;
    }
  }
  return true;
}

static_assert(validateSettingsStandardTools(),
              "Every entry in kSettingsStandardToolOrder must define "
              "settings_icon_name, settings_button_id, and settings_tooltip.");

[[nodiscard]] inline bool
isBuiltinToolVisible(const Brushes::BrushController *controller,
                     BuiltinToolKind kind) noexcept {
  if (kind == BuiltinToolKind::NpcSpawn) {
    return controller != nullptr && controller->mapUsesSplitSpawns();
  }
  return true;
}

[[nodiscard]] inline Brushes::IBrush *
resolveBuiltinToolBrush(Brushes::BrushController *controller,
                        BuiltinToolKind kind) noexcept {
  if (!controller) {
    return nullptr;
  }
  switch (kind) {
  case BuiltinToolKind::Spawn:
    return controller->getSpawnBrush();
  case BuiltinToolKind::NpcSpawn:
    return controller->getNpcSpawnBrush();
  case BuiltinToolKind::ProtectionZone:
    return controller->getPZBrush();
  case BuiltinToolKind::NoPvp:
    return controller->getNoPvpBrush();
  case BuiltinToolKind::NoLogout:
    return controller->getNoLogoutBrush();
  case BuiltinToolKind::PvpZone:
    return controller->getPvpZoneBrush();
  case BuiltinToolKind::Eraser:
    return controller->getEraserBrush();
  case BuiltinToolKind::House:
    return controller->getHouseBrush();
  case BuiltinToolKind::Waypoint:
    return controller->getWaypointBrush();
  case BuiltinToolKind::HouseExit:
    return controller->getHouseExitBrush();
  case BuiltinToolKind::OptionalBorder:
    return controller->getOptionalBorderBrush();
  case BuiltinToolKind::DoorNormal:
    return controller->getNormalDoorBrush();
  case BuiltinToolKind::DoorNormalAlt:
    return controller->getNormalAltDoorBrush();
  case BuiltinToolKind::DoorLocked:
    return controller->getLockedDoorBrush();
  case BuiltinToolKind::DoorQuest:
    return controller->getQuestDoorBrush();
  case BuiltinToolKind::DoorMagic:
    return controller->getMagicDoorBrush();
  case BuiltinToolKind::DoorArchway:
    return controller->getArchwayBrush();
  case BuiltinToolKind::DoorWindow:
    return controller->getWindowBrush();
  case BuiltinToolKind::DoorHatchWindow:
    return controller->getHatchWindowBrush();
  case BuiltinToolKind::PaletteGround:
  case BuiltinToolKind::PaletteRaw:
    return nullptr;
  }
  return nullptr;
}

} // namespace MapEditor::UI
