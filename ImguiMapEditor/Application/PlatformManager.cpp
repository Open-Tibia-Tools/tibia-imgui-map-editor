#include "Application/PlatformManager.h"
#include "Application/EditorSession.h"
#include "Rendering/Core/GpuDevice.h"
#include "Services/AppSettings.h"
#include "Services/StoragePaths.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ImGuiTexture.h"
#include <filesystem>
#include <spdlog/spdlog.h>
#include <system_error>
#include <utility>

namespace MapEditor {

static_assert(Services::AppSettings::DEFAULT_UI_FONT_SIZE ==
                      UI::Typography::DEFAULT_BASE_SIZE &&
                  Services::AppSettings::MIN_UI_FONT_SIZE ==
                      UI::Typography::MIN_BASE_SIZE &&
                  Services::AppSettings::MAX_UI_FONT_SIZE ==
                      UI::Typography::MAX_BASE_SIZE,
              "AppSettings UI font size bounds must match UI::Typography.");

PlatformManager::PlatformManager() = default;

PlatformManager::~PlatformManager() { shutdown(); }

bool PlatformManager::initializeWindow(Services::ConfigService &config) {
  if (window_initialized_) {
    return true;
  }

  if (!window_controller_.initialize(config)) {
    return false;
  }

  file_dialog_service_.setWindow(&window_controller_.getWindow());
  window_initialized_ = true;
  return true;
}

bool PlatformManager::initializeImGui(
    Rendering::GpuDevice &gpu_device, Services::ConfigService &config,
    const Services::AppSettings &app_settings) {
  if (!window_initialized_) {
    return false;
  }

  imgui_context_data_.slot_style = app_settings.slotStyle;
  imgui_context_data_.typography_base_size =
      UI::Typography::clampBaseSize(app_settings.getUiFontSize());

  Platform::ImGuiBackendConfig backend_config{
      .ini_path = config.getImGuiIniPath(),
      .reference_font_size = UI::Typography::DEFAULT_BASE_SIZE,
      .on_context_created =
          [this]() {
            if (!UI::attachImGuiContextData(&imgui_context_data_)) {
              spdlog::warn("Failed to attach ImGuiContextData (foreign "
                           "ImGuiIO::UserData active)");
            }
          },
      .on_context_destroying =
          [this]() { (void)UI::detachImGuiContextData(&imgui_context_data_); },
      .apply_theme = [](ThemeType t) { ApplyTheme(t); },
      .get_base_font_size = []() { return UI::Typography::getBaseSize(); },
      .set_bold_font = [](ImFont *font) { UI::Typography::setBoldFont(font); },
      .set_sampler_callbacks =
          [](Platform::ImGuiDrawCallback set_nearest,
             Platform::ImGuiDrawCallback reset_render_state) {
            UI::SetSamplerCallbacks(UI::SamplerCallbacks{
                .set_nearest = set_nearest,
                .reset_render_state = reset_render_state,
            });
          },
  };

  const auto storage_paths = getStoragePaths();
  if (const auto exe_dir = storage_paths.getExecutableDir();
      !exe_dir.empty()) {
    backend_config.font_search_dirs.push_back(exe_dir / "data" / "fonts");
  }
  std::error_code ec;
  if (const auto cwd = std::filesystem::current_path(ec);
      !ec && !cwd.empty()) {
    backend_config.font_search_dirs.push_back(cwd / "data" / "fonts");
  }
  if (const auto bundled_data = storage_paths.getBundledDataDir();
      !bundled_data.empty()) {
    backend_config.font_search_dirs.push_back(bundled_data / "fonts");
  }

  if (!imgui_backend_.initialize(window_controller_.getWindow(), gpu_device,
                                 std::move(backend_config))) {
    return false;
  }

  applyVisualSettings(app_settings);
  return true;
}

void PlatformManager::applyVisualSettings(
    const Services::AppSettings &app_settings) {
  ApplyTheme(app_settings.theme);
  imgui_backend_.setTheme(app_settings.theme);
  UI::setActiveSlotStyle(app_settings.slotStyle);
  UI::Typography::setBaseSize(app_settings.getUiFontSize());
}

void PlatformManager::shutdownImGui() { imgui_backend_.shutdown(); }

void PlatformManager::shutdownWindow() {
  if (window_initialized_) {
    file_dialog_service_.setWindow(nullptr);
    window_controller_.shutdown();
    window_initialized_ = false;
    title_synced_ = false;
    last_title_session_id_ = 0u;
    last_title_modified_ = false;
    last_title_file_path_.clear();
    last_window_title_.clear();
    title_sync_count_ = 0u;
  }
}

void PlatformManager::shutdown() {
  shutdownImGui();
  shutdownWindow();
}

bool PlatformManager::update() { return window_controller_.update(); }

bool PlatformManager::isWindowDestroyed() const noexcept {
  return window_controller_.isWindowDestroyed();
}

std::string PlatformManager::formatWindowTitle(
    AppStateManager::State state,
    const AppLogic::EditorSession *active_session) {
  if (state == AppStateManager::State::Editor && active_session != nullptr) {
    const std::string display_name = active_session->getDisplayName();
    if (!display_name.empty()) {
      std::string title;
      title.reserve(display_name.size() + 3u + 16u);
      title.append(display_name);
      title.append(" - ");
      title.append(kBaseWindowTitle);
      return title;
    }
  }
  return std::string(kBaseWindowTitle);
}

void PlatformManager::syncWindowTitle(
    AppStateManager::State state,
    const AppLogic::EditorSession *active_session) {
  const uint64_t session_id = active_session ? active_session->getID() : 0u;
  const bool modified = active_session ? active_session->isModified() : false;
  const bool path_matches =
      active_session
          ? (active_session->getFilePath().native() ==
             last_title_file_path_.native())
          : last_title_file_path_.empty();

  if (title_synced_ && state == last_title_state_ &&
      session_id == last_title_session_id_ &&
      modified == last_title_modified_ && path_matches) {
    return;
  }

  title_synced_ = true;
  last_title_state_ = state;
  last_title_session_id_ = session_id;
  last_title_modified_ = modified;
  if (active_session) {
    last_title_file_path_ = active_session->getFilePath();
  } else {
    last_title_file_path_.clear();
  }

  const std::string desired = formatWindowTitle(state, active_session);
  if (desired != last_window_title_) {
    last_window_title_ = desired;
    ++title_sync_count_;
    window_controller_.getWindow().setTitle(last_window_title_);
  }
}

void PlatformManager::saveWindowState(Services::ConfigService &config) const {
  window_controller_.saveState(config);
}

} // namespace MapEditor
