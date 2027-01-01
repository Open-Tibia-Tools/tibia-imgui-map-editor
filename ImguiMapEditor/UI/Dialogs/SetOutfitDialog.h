#pragma once

#include "Domain/GamePreviewState.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/Outfit/OutfitPickerWidget.h"
#include <array>
#include <functional>

namespace MapEditor::Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
} // namespace MapEditor::Services

namespace MapEditor::UI {

class SetOutfitDialog {
public:
  using ApplyCallback =
      std::function<void(const Domain::PreviewPlayerProfile &)>;

  void open(const Domain::PreviewPlayerProfile &current,
            ApplyCallback on_apply);
  void close();
  void render(const Services::ClientDataService *client_data,
              Services::SpriteManager *sprite_manager,
              bool read_only = false);
  void setAppSettings(Services::AppSettings *app_settings) noexcept {
    app_settings_ = app_settings;
  }

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }

private:
  void renderPlayerSettingsSection();
  void renderFooter();

  Domain::PreviewPlayerProfile draft_profile_{};
  Services::AppSettings *app_settings_ = nullptr;
  ApplyCallback on_apply_;
  OutfitPickerWidget picker_;

  bool is_open_ = false;
  bool should_open_ = false;
  Utils::DialogEscapeGuard escape_guard_{};
  std::array<char, 64> nickname_buf_{};
};

} // namespace MapEditor::UI
