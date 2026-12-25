#pragma once

#include <string>

namespace MapEditor::Services::Map {
struct PodiumPropertyEdit;
} // namespace MapEditor::Services::Map

namespace MapEditor::UI::Properties {

/**
 * Reusable ImGui widget wrappers with input validation.
 * All methods return true if the value was modified.
 */
class PropertyWidgets {
public:
  // Common item properties
  static bool inputActionId(int &value);
  static bool inputUniqueId(int &value);
  static bool inputCount(int &value, int max_count);
  static bool inputTier(int &value);
  static bool inputDoorId(int &value);
  static bool inputCharges(int &value);

  // Position input (teleport destination)
  static bool inputPosition(int &x, int &y, int &z, int max_x = 65535,
                            int max_y = 65535);

  // Direction dropdown (N/E/S/W)
  static bool inputDirection(int &direction);

  // Fluid type dropdown
  static bool inputFluidType(int &fluid_type);

  // Outfit editor for podium
  static bool inputOutfit(Services::Map::PodiumPropertyEdit &podium);

  // Unbounded multiline text input (imgui_stdlib.h)
  static bool inputText(std::string &text);

  // Spawn properties
  static bool inputSpawnRadius(int &radius, int max_radius = 30);
  static bool inputSpawnTime(int &seconds);

  // Depot ID (town link)
  static bool inputDepotId(int &depot_id);
};

} // namespace MapEditor::UI::Properties
