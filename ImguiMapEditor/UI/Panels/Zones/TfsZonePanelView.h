#pragma once

#include "IZonePanelView.h"

namespace MapEditor::UI {

class TfsZonePanelView final : public IZonePanelView {
public:
  [[nodiscard]] std::string_view systemId() const noexcept override;
  [[nodiscard]] std::string_view displayName() const noexcept override;
  ZonePanelRenderResult render(Domain::ChunkedMap &map,
                               Domain::History::HistoryManager *history,
                               uint16_t active_zone_id) override;
};

} // namespace MapEditor::UI
