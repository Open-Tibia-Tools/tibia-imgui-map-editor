#include "PropertyWidgets.h"

#include "Core/Config.h"
#include "Domain/FluidColorMap.h"
#include "Services/Map/EntityPropertyService.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <imgui.h>
#include <limits>
#include <misc/cpp/imgui_stdlib.h>

namespace MapEditor::UI::Properties {

namespace {

constexpr int kMaxUint16Attr = std::numeric_limits<uint16_t>::max();
constexpr int kMaxUint8Attr = std::numeric_limits<uint8_t>::max();
constexpr int kMaxOutfitColor = 132;
constexpr int kMaxOutfitAddon = 3;

} // namespace

bool PropertyWidgets::inputActionId(int &value) {
  const bool changed = ImGui::InputInt("Action ID", &value);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Script identifier (100-65535, 0=none)");
  }
  value = std::clamp(value, 0, kMaxUint16Attr);
  return changed;
}

bool PropertyWidgets::inputUniqueId(int &value) {
  const bool changed = ImGui::InputInt("Unique ID", &value);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Global map identifier (1000-65535, 0=none)");
  }
  value = std::clamp(value, 0, kMaxUint16Attr);
  return changed;
}

bool PropertyWidgets::inputCount(int &value, int max_count) {
  const bool changed = ImGui::InputInt("Count", &value);
  value = std::clamp(value, 1, std::max(1, max_count));
  return changed;
}

bool PropertyWidgets::inputTier(int &value) {
  const bool changed = ImGui::InputInt("Tier", &value);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Item tier (0-255, OTBM v4)");
  }
  value = std::clamp(value, 0, kMaxUint8Attr);
  return changed;
}

bool PropertyWidgets::inputDoorId(int &value) {
  const bool changed = ImGui::InputInt("Door ID", &value);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("House door identifier (0-255)");
  }
  value = std::clamp(value, 0, kMaxUint8Attr);
  return changed;
}

bool PropertyWidgets::inputCharges(int &value) {
  const bool changed = ImGui::InputInt("Charges", &value);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Item charges (0-65535)");
  }
  value = std::clamp(value, 0, kMaxUint16Attr);
  return changed;
}

bool PropertyWidgets::inputPosition(int &x, int &y, int &z, int max_x,
                                    int max_y) {
  bool changed = false;
  ImGui::TextUnformatted("Destination:");

  ImGui::PushItemWidth(80);
  ImGui::TextUnformatted("X:");
  ImGui::SameLine();
  changed |= ImGui::InputInt("##posX", &x, 0, 0);
  ImGui::SameLine();
  ImGui::TextUnformatted("Y:");
  ImGui::SameLine();
  changed |= ImGui::InputInt("##posY", &y, 0, 0);
  ImGui::SameLine();
  ImGui::TextUnformatted("Z:");
  ImGui::SameLine();
  ImGui::PushItemWidth(50);
  changed |= ImGui::InputInt("##posZ", &z, 0, 0);
  ImGui::PopItemWidth();
  ImGui::PopItemWidth();

  x = std::clamp(x, 0, std::max(0, max_x));
  y = std::clamp(y, 0, std::max(0, max_y));
  z = std::clamp(z, static_cast<int>(Config::Map::MIN_FLOOR),
                 static_cast<int>(Config::Map::MAX_FLOOR));
  return changed;
}

bool PropertyWidgets::inputDirection(int &direction) {
  static constexpr std::array<const char *, 4> kDirs = {
      "North", "East", "South", "West"};
  direction = std::clamp(direction, 0, static_cast<int>(kDirs.size()) - 1);
  return ImGui::Combo("Direction", &direction, kDirs.data(),
                      static_cast<int>(kDirs.size()));
}

bool PropertyWidgets::inputFluidType(int &fluid_type) {
  struct FluidEntry {
    uint16_t id;
    const char *name;
  };
  static constexpr std::array<FluidEntry, 20> kFluids = {{
      {Domain::LIQUID_NONE, "Empty"},
      {Domain::LIQUID_WATER, "Water"},
      {Domain::LIQUID_BLOOD, "Blood"},
      {Domain::LIQUID_BEER, "Beer"},
      {Domain::LIQUID_SLIME, "Slime"},
      {Domain::LIQUID_LEMONADE, "Lemonade"},
      {Domain::LIQUID_MILK, "Milk"},
      {Domain::LIQUID_MANAFLUID, "Mana"},
      {Domain::LIQUID_LIFEFLUID, "Life"},
      {Domain::LIQUID_OIL, "Oil"},
      {Domain::LIQUID_URINE, "Urine"},
      {Domain::LIQUID_COCONUT_MILK, "Coconut Milk"},
      {Domain::LIQUID_WINE, "Wine"},
      {Domain::LIQUID_MUD, "Mud"},
      {Domain::LIQUID_FRUIT_JUICE, "Fruit Juice"},
      {Domain::LIQUID_LAVA, "Lava"},
      {Domain::LIQUID_RUM, "Rum"},
      {Domain::LIQUID_SWAMP, "Swamp"},
      {Domain::LIQUID_TEA, "Tea"},
      {Domain::LIQUID_MEAD, "Mead"},
  }};

  size_t current_idx = 0;
  for (size_t i = 0; i < kFluids.size(); ++i) {
    if (static_cast<int>(kFluids[i].id) == fluid_type) {
      current_idx = i;
      break;
    }
  }

  bool changed = false;
  if (ImGui::BeginCombo("Fluid Type", kFluids[current_idx].name)) {
    for (size_t i = 0; i < kFluids.size(); ++i) {
      const bool is_selected = (i == current_idx);
      if (ImGui::Selectable(kFluids[i].name, is_selected)) {
        fluid_type = static_cast<int>(kFluids[i].id);
        changed = true;
      }
      if (is_selected) {
        ImGui::SetItemDefaultFocus();
      }
    }
    ImGui::EndCombo();
  }
  return changed;
}

bool PropertyWidgets::inputOutfit(Services::Map::PodiumPropertyEdit &o) {
  bool changed = false;

  changed |= ImGui::InputInt("Look Type", &o.look_type);
  o.look_type = std::clamp(o.look_type, 0, kMaxUint16Attr);

  ImGui::TextUnformatted("Colors:");
  ImGui::PushItemWidth(55);
  changed |= ImGui::InputInt("Head##out", &o.look_head);
  ImGui::SameLine();
  changed |= ImGui::InputInt("Body##out", &o.look_body);
  ImGui::SameLine();
  changed |= ImGui::InputInt("Legs##out", &o.look_legs);
  ImGui::SameLine();
  changed |= ImGui::InputInt("Feet##out", &o.look_feet);
  ImGui::PopItemWidth();

  o.look_head = std::clamp(o.look_head, 0, kMaxOutfitColor);
  o.look_body = std::clamp(o.look_body, 0, kMaxOutfitColor);
  o.look_legs = std::clamp(o.look_legs, 0, kMaxOutfitColor);
  o.look_feet = std::clamp(o.look_feet, 0, kMaxOutfitColor);

  changed |= ImGui::InputInt("Addon", &o.look_addon);
  o.look_addon = std::clamp(o.look_addon, 0, kMaxOutfitAddon);

  ImGui::Separator();
  ImGui::TextUnformatted("Mount:");
  changed |= ImGui::InputInt("Mount Type", &o.look_mount);
  o.look_mount = std::clamp(o.look_mount, 0, kMaxUint16Attr);

  if (o.look_mount > 0) {
    ImGui::PushItemWidth(55);
    changed |= ImGui::InputInt("Head##mnt", &o.mount_head);
    ImGui::SameLine();
    changed |= ImGui::InputInt("Body##mnt", &o.mount_body);
    ImGui::SameLine();
    changed |= ImGui::InputInt("Legs##mnt", &o.mount_legs);
    ImGui::SameLine();
    changed |= ImGui::InputInt("Feet##mnt", &o.mount_feet);
    ImGui::PopItemWidth();

    o.mount_head = std::clamp(o.mount_head, 0, kMaxOutfitColor);
    o.mount_body = std::clamp(o.mount_body, 0, kMaxOutfitColor);
    o.mount_legs = std::clamp(o.mount_legs, 0, kMaxOutfitColor);
    o.mount_feet = std::clamp(o.mount_feet, 0, kMaxOutfitColor);
  }

  return changed;
}

bool PropertyWidgets::inputText(std::string &text) {
  return ImGui::InputTextMultiline("##text", &text, ImVec2(-1, 100),
                                   ImGuiInputTextFlags_AllowTabInput);
}

bool PropertyWidgets::inputSpawnRadius(int &radius, int max_radius) {
  const int clamped_max = std::clamp(max_radius, Config::Spawn::MIN_RADIUS,
                                     Config::Spawn::MAX_RADIUS);
  const bool changed = ImGui::SliderInt("Radius", &radius,
                                        Config::Spawn::MIN_RADIUS, clamped_max);
  radius = std::clamp(radius, Config::Spawn::MIN_RADIUS, clamped_max);
  return changed;
}

bool PropertyWidgets::inputSpawnTime(int &seconds) {
  const bool changed = ImGui::InputInt("Spawn Time (s)", &seconds);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Respawn time in seconds (%d-%d)",
                      Config::Spawn::MIN_SPAWN_TIME,
                      Config::Spawn::MAX_SPAWN_TIME);
  }
  seconds = std::clamp(seconds, Config::Spawn::MIN_SPAWN_TIME,
                       Config::Spawn::MAX_SPAWN_TIME);
  return changed;
}

bool PropertyWidgets::inputDepotId(int &depot_id) {
  const bool changed = ImGui::InputInt("Depot ID", &depot_id);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Town depot identifier (0-65535)");
  }
  depot_id = std::clamp(depot_id, 0, kMaxUint16Attr);
  return changed;
}

} // namespace MapEditor::UI::Properties
