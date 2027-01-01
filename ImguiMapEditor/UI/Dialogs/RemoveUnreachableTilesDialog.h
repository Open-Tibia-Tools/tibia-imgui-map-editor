#pragma once

#include "Services/Map/UnreachableTilesService.h"
#include "UI/Utils/UIUtils.h"
#include <cstdint>

namespace MapEditor::UI {

/**
 * Transient configuration modal for Map -> Remove unreachable tiles...
 * (RME Redux `RemoveUnreachableDialog` parity).
 *
 * Pure ImGui view: holds transient form state only and performs no map
 * mutation or file I/O.
 */
class RemoveUnreachableTilesDialog {
public:
  enum class Result : uint8_t {
    None = 0,
    Confirmed,
    Cancelled,
  };

  void open();
  void close() noexcept;

  [[nodiscard]] bool isOpen() const noexcept { return should_open_ || is_open_; }
  [[nodiscard]] Services::UnreachableTilesSettings getSettings() const noexcept;
  [[nodiscard]] Result render();

private:
  void renderViewportSection();
  void renderMultiFloorSection();
  void renderCleanupOptionsSection();
  void renderFooterButtons(bool &confirm_clicked, bool &cancel_clicked) const;

  bool should_open_ = false;
  bool is_open_ = false;
  bool use_custom_viewport_ = false;
  int32_t custom_width_ =
      Services::UnreachableTilesSettings::kDefaultCustomViewportWidth;
  int32_t custom_height_ =
      Services::UnreachableTilesSettings::kDefaultCustomViewportHeight;
  bool multi_floor_ = true;
  Services::UnreachableFloorScope floor_scope_ =
      Services::UnreachableFloorScope::All;
  int32_t safety_margin_ =
      Services::UnreachableTilesSettings::kDefaultSafetyMargin;
  bool create_backup_ = true;
  Utils::DialogEscapeGuard escape_guard_{};
};

} // namespace MapEditor::UI
