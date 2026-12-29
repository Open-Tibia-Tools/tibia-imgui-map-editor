#pragma once

#include "Core/ThemeType.h"
#include <functional>

namespace MapEditor {

namespace Domain {
struct SelectionSettings;
}

namespace Services {
struct AppSettings;
class BrushSettingsService;
struct ViewSettings;
} // namespace Services

namespace UI {

/**
 * Non-owning settings bundle passed to Editor tab preference sections.
 */
struct PreferencesEditorContext {
  Services::AppSettings *app_settings = nullptr;
  Services::ViewSettings *view_settings = nullptr;
  Domain::SelectionSettings *selection_settings = nullptr;
  Services::BrushSettingsService *brush_settings = nullptr;
  ThemeType *theme_ptr = nullptr;
  const std::function<void()> *on_apply_settings = nullptr;

  void notifySettingsChanged() const {
    if (on_apply_settings && *on_apply_settings) {
      (*on_apply_settings)();
    }
  }
};

} // namespace UI
} // namespace MapEditor
