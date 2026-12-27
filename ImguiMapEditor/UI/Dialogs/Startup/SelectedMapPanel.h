#pragma once
#include "UI/DTOs/SelectedMapInfo.h"
#include "UI/Dialogs/Startup/StartupUiHelpers.h"
#include <string>

namespace MapEditor {
namespace UI {

/**
 * Renders the Map Details panel for the StartupDialog.
 */
class SelectedMapPanel {
public:
  void setMapInfo(const SelectedMapInfo &info) { map_info_ = info; }
  const SelectedMapInfo &getMapInfo() const { return map_info_; }

  void setCompatibility(const StartupCompatibilityFlags &compat) {
    compat_ = compat;
  }

  [[nodiscard]] static std::string formatSummary(const SelectedMapInfo &info);

  void render();

private:
  SelectedMapInfo map_info_;
  StartupCompatibilityFlags compat_;
};

} // namespace UI
} // namespace MapEditor
