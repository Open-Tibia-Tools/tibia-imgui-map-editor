#pragma once

#include <cstdint>
#include <string_view>

namespace MapEditor::Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::UI {

struct ZonePanelRenderResult {
  bool selection_changed = false;
  uint16_t active_zone_id = 0;
};

class IZonePanelView {
public:
  virtual ~IZonePanelView() = default;

  [[nodiscard]] virtual std::string_view systemId() const noexcept = 0;
  [[nodiscard]] virtual std::string_view displayName() const noexcept = 0;
  virtual ZonePanelRenderResult render(Domain::ChunkedMap &map,
                                       Domain::History::HistoryManager *history,
                                       uint16_t active_zone_id) = 0;
};

} // namespace MapEditor::UI
