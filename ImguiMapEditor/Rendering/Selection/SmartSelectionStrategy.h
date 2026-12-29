#pragma once
#include "ISelectionStrategy.h"

namespace MapEditor::Services {
class ClientDataService;
}

namespace MapEditor::Rendering {

/**
 * Smart Selection Strategy (Default).
 * Context-sensitive logical selection with priority:
 * Spawn > Creature > Top Item > Ground (honoring ViewSettings visibility).
 * Returns SelectionEntry::invalid() on empty or hidden tiles.
 */
class SmartSelectionStrategy : public ISelectionStrategy {
public:
  explicit SmartSelectionStrategy(
      const Services::ClientDataService *client_data = nullptr);

  [[nodiscard]] Domain::Selection::SelectionEntry
  selectAt(const Domain::ChunkedMap *map, const Domain::Position &pos,
           const glm::vec2 &pixel_offset = {0.0f, 0.0f},
           const SelectionPickContext &ctx = {}) const override;

  [[nodiscard]] HoverTargetInfo
  pickHoverTarget(const Domain::ChunkedMap *map, const Domain::Position &pos,
                  const glm::vec2 &pixel_offset = {0.0f, 0.0f},
                  const SelectionPickContext &ctx = {}) const override;

private:
  const Services::ClientDataService *client_data_ = nullptr;
};

} // namespace MapEditor::Rendering
