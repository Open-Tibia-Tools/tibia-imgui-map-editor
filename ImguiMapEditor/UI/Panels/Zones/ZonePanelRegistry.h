#pragma once

#include "IZonePanelView.h"
#include <memory>
#include <string_view>
#include <vector>

namespace MapEditor::UI {

class ZonePanelRegistry {
public:
  ZonePanelRegistry() = default;

  void registerView(std::unique_ptr<IZonePanelView> view);

  [[nodiscard]] IZonePanelView *find(std::string_view system_id) noexcept;
  [[nodiscard]] const IZonePanelView *
  find(std::string_view system_id) const noexcept;
  [[nodiscard]] const std::vector<std::unique_ptr<IZonePanelView>> &
  all() const noexcept {
    return views_;
  }
  [[nodiscard]] std::unique_ptr<ZonePanelRegistry> clone() const;

  [[nodiscard]] static ZonePanelRegistry createDefault();

private:
  std::vector<std::unique_ptr<IZonePanelView>> views_;
};

} // namespace MapEditor::UI
