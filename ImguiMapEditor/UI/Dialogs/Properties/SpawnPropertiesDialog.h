#pragma once

#include "BasePropertiesDialog.h"
#include "Core/Config.h"
#include "Domain/Position.h"
#include "Services/Map/EntityPropertyService.h"
#include <cstdint>
#include <functional>

namespace MapEditor::UI {

/**
 * Pure ImGui non-modal properties window for editing spawn properties (radius
 * and split-mode NPC radius). Domain/history mutations live in
 * Services::Map::EntityPropertyService.
 */
class SpawnPropertiesDialog : public BasePropertiesDialog {
public:
  using ApplyCallback = std::function<Services::Map::EntityPropertyUpdateResult(
      const Services::Map::SpawnPropertyEdit &)>;
  using LivenessCheck = std::function<bool()>;

  struct OpenArgs {
    Domain::Position position{};
    int32_t initial_radius = Config::Spawn::MIN_RADIUS;
    int32_t initial_npc_radius = 0;
    bool show_npc_radius = false;
    bool has_monsters = true;
    bool has_npcs = true;
    ApplyCallback on_apply;
    LivenessCheck is_target_alive;
    SaveCallback on_saved;
  };

  SpawnPropertiesDialog() = default;

  void open(OpenArgs args);

  void setEditValues(const Services::Map::SpawnPropertyEdit &edit) noexcept;
  [[nodiscard]] Services::Map::SpawnPropertyEdit getEditValues() const noexcept;
  [[nodiscard]] bool showsNpcRadius() const noexcept {
    return show_npc_radius_;
  }

  // BasePropertiesDialog implementation
  void renderContent() override;
  [[nodiscard]] bool onSave() override;
  void onClose() override;

  // Expose render() from base class with specific title
  void render() {
    BasePropertiesDialog::render("Spawn Properties", ImVec2(280, 0));
  }

private:
  Domain::Position spawn_position_;
  ApplyCallback on_apply_;
  LivenessCheck is_target_alive_;

  // Snapshot / editable values
  int radius_ = Config::Spawn::MIN_RADIUS;
  int npc_radius_ = 0;
  bool show_npc_radius_ = false;
  bool has_monsters_ = true;
  bool has_npcs_ = true;
};

} // namespace MapEditor::UI
