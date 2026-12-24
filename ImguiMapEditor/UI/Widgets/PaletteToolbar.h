#pragma once

#include "Services/AppSettings.h"

#include <array>
#include <cstddef>

namespace MapEditor::UI {

/**
 * Action flags returned by PaletteToolbar::render() for the current frame.
 * Caller uses settingsChanged to persist SettingsRegistry and filterChanged /
 * submitFirstMatch to update PaletteGridModel or jump to the first match.
 */
struct PaletteToolbarResult {
  bool filterChanged = false;
  bool filterCleared = false;
  bool settingsChanged = false;
  bool submitFirstMatch = false;
  bool unassignedToggled = false;
  bool hideEmptyToggled = false;
};

/**
 * Compact 2-row Palette toolbar matching REDUX-WX's 8-button tool strip plus
 * budgeted search bar with clear button, Escape-to-clear, and Enter-to-submit.
 *
 * Row 1 (wraps gracefully on narrow panels):
 *   1. Sort ascending (A-Z) popup (By ID / By Name / Default)
 *   2. Sort descending (Z-A) popup (By ID / By Name / Default)
 *   3. Toggle labels (disabled in List mode)
 *   4. Tile size / View mode popup (32/48/64/96/128 + List)
 *   5. Brush indicator (dog-ear) toggle
 *   6. Decay markers toggle
 *   7. Grid spacing popup (Compact 2px / Normal 4px / Relaxed 6px)
 *   8. Filter all tilesets and palettes toggle
 *   9. Show unassigned brushes toggle (optional, All brushes palette only)
 *  10. Hide empty placeholder items toggle (optional, All items palette only, default ON)
 * Row 2:
 *   Search input with budgeted clear button.
 */
struct PaletteToolbarOptions {
  bool showFilterAll = true;
  const char *filterAllTooltip = nullptr;
  bool *filterAllOverride = nullptr;
  const char *searchHint = nullptr;
  const char *searchTooltip = nullptr;
  bool showUnassignedToggle = false;
  bool unassignedOnly = false;
  bool showHideEmptyToggle = false;
  bool hideEmptyItems = true;
};

class PaletteToolbar {
public:
  static constexpr std::array<int, 5> kIconSizePresets{32, 48, 64, 96, 128};

  PaletteToolbarResult render(Services::AppSettings &settings, char *searchBuf,
                              size_t searchBufSize,
                              const char *idScope = "PaletteToolbar",
                              const PaletteToolbarOptions &options = {});

  void requestFocusSearch() noexcept { focusSearchRequested_ = true; }

private:
  void renderActionButtonsRow(Services::AppSettings &settings,
                              PaletteToolbarResult &result,
                              const PaletteToolbarOptions &options);
  void renderSearchRow(Services::AppSettings &settings, char *searchBuf,
                       size_t searchBufSize, PaletteToolbarResult &result,
                       const PaletteToolbarOptions &options);

  bool focusSearchRequested_ = false;
};

} // namespace MapEditor::UI
