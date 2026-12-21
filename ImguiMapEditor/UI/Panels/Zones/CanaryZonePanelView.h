#pragma once

#include "IZonePanelView.h"
#include <string>

namespace MapEditor::UI {

class CanaryZonePanelView final : public IZonePanelView {
public:
  [[nodiscard]] std::string_view systemId() const noexcept override;
  [[nodiscard]] std::string_view displayName() const noexcept override;
  ZonePanelRenderResult render(Domain::ChunkedMap &map,
                               Domain::History::HistoryManager *history,
                               uint16_t active_zone_id) override;

private:
  std::string new_zone_name_;
  std::string rename_buffer_;
  uint16_t renaming_id_ = 0;
};

} // namespace MapEditor::UI
