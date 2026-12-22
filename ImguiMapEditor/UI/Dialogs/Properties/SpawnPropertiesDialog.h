#pragma once
#include "BasePropertiesDialog.h"
#include "Domain/Position.h"
#include "Domain/Spawn.h"

namespace MapEditor::Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
} // namespace History
} // namespace MapEditor::Domain

namespace MapEditor::UI {

/**
 * Modal dialog for editing spawn properties (radius and split-mode NPC radius)
 * with full HistoryManager undo/redo support.
 */
class SpawnPropertiesDialog : public BasePropertiesDialog {
public:
  SpawnPropertiesDialog() = default;

  /**
   * Open dialog for the given spawn.
   * When map and history are supplied, edits are recorded as an undoable
   * ActionType::Properties history operation.
   */
  void open(Domain::Spawn *spawn, const Domain::Position &pos,
            SaveCallback on_save = nullptr, Domain::ChunkedMap *map = nullptr,
            Domain::History::HistoryManager *history = nullptr);

  // BasePropertiesDialog implementation
  void renderContent() override;
  void onSave() override;
  void onClose() override;

  // Expose render() from base class with specific title
  void render() { BasePropertiesDialog::render("Spawn Properties", ImVec2(280, 0)); }

  [[nodiscard]] bool didSaveChanges() const noexcept { return saved_changes_; }

private:
  [[nodiscard]] bool showNpcRadiusField() const noexcept;

  Domain::Spawn *current_spawn_ = nullptr;
  Domain::ChunkedMap *map_ = nullptr;
  Domain::History::HistoryManager *history_ = nullptr;
  Domain::Position spawn_position_;
  bool saved_changes_ = false;

  // Editable values
  int radius_ = 1;
  int npc_radius_ = 0;
};

} // namespace MapEditor::UI
