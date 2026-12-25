#pragma once

#include "BasePropertiesDialog.h"
#include "Core/Config.h"
#include "Domain/Position.h"
#include "Services/Map/EntityPropertyService.h"
#include <cstdint>
#include <functional>
#include <string>

namespace MapEditor::UI {

/**
 * Pure ImGui non-modal properties window for editing creature properties.
 * Holds only snapshot values and callbacks; domain/history mutations live in
 * Services::Map::EntityPropertyService.
 */
class CreaturePropertiesDialog : public BasePropertiesDialog {
public:
  using ApplyCallback = std::function<Services::Map::EntityPropertyUpdateResult(
      const Services::Map::CreaturePropertyEdit &)>;
  using LivenessCheck = std::function<bool()>;

  struct OpenArgs {
    std::string creature_name;
    Domain::Position position{};
    int32_t initial_spawn_time = Config::Spawn::DEFAULT_SPAWN_TIME;
    int32_t initial_direction = 2;
    ApplyCallback on_apply;
    LivenessCheck is_target_alive;
    SaveCallback on_saved;
  };

  CreaturePropertiesDialog() = default;

  void open(OpenArgs args);

  void setEditValues(const Services::Map::CreaturePropertyEdit &edit) noexcept;
  [[nodiscard]] Services::Map::CreaturePropertyEdit
  getEditValues() const noexcept;

  // BasePropertiesDialog implementation
  void renderContent() override;
  [[nodiscard]] bool onSave() override;
  void onClose() override;

  // Expose render() from base class with specific title
  void render() {
    BasePropertiesDialog::render("Creature Properties", ImVec2(300, 0));
  }

private:
  std::string creature_name_;
  Domain::Position creature_pos_;
  ApplyCallback on_apply_;
  LivenessCheck is_target_alive_;

  // Editable values
  int spawn_time_ = Config::Spawn::DEFAULT_SPAWN_TIME; // seconds
  int direction_ = 2; // 0=North, 1=East, 2=South, 3=West
};

} // namespace MapEditor::UI
