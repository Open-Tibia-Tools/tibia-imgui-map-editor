#pragma once

#include "Domain/GamePreviewState.h"
#include "Domain/LightingSettings.h"
#include "Domain/Position.h"
#include "Rendering/Core/Framebuffer.h"
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
struct Outfit;
} // namespace Domain

namespace Rendering {
struct AnimationTicks;
struct FramebufferCrop;
class IngamePreviewRenderer;
class MapRenderer;
} // namespace Rendering

namespace Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
struct ViewSettings;
} // namespace Services

namespace AppLogic {
class EditorSession;
} // namespace AppLogic

namespace UI {

// Shared lighting UI helpers (implemented in IngameBoxToolbar.cpp).
[[nodiscard]] const char* worldLightPresetName(Domain::WorldLightPreset preset) noexcept;
[[nodiscard]] Domain::WorldLightPreset detectWorldLightPreset(int intensity, int color) noexcept;
bool renderWorldLightPresetCombo(const char* id, int& intensity, int& color,
                                 Domain::WorldLightPreset* out_preset = nullptr);
bool renderLightColorPaletteGrid(const char* id, int& color_index);
bool renderLightColorSwatchButton(const char* button_id, const char* popup_id,
                                  int& color_index, float size);

/**
 * Floating OTClient-parity Ingame Preview window with controllable explorer
 * player, follow-cursor fallback, independent lighting, and viewport options.
 */
class IngameBoxWindow {
public:
    using OpenSetOutfitCallback = std::function<void(
        const Domain::Outfit&,
        Services::ClientDataService*,
        Services::SpriteManager*,
        std::function<void(const Domain::Outfit&)>)>;

    IngameBoxWindow();
    ~IngameBoxWindow();

    void render(Domain::ChunkedMap* map,
                Rendering::MapRenderer* renderer,
                Services::ViewSettings& settings,
                const Domain::Position& cursor_pos,
                bool* p_open = nullptr,
                const Rendering::AnimationTicks* anim_ticks = nullptr);

    bool isOpen() const { return is_open_; }
    void setOpen(bool open) { is_open_ = open; }
    void toggle() { is_open_ = !is_open_; }

    bool isFollowingCursor() const {
        return state_.control_mode == Domain::PreviewControlMode::FollowCursor;
    }
    void setFollowCursor(bool follow);

    void setOpenSetOutfitCallback(OpenSetOutfitCallback cb) {
        on_open_set_outfit_ = std::move(cb);
    }

    void setAppSettings(Services::AppSettings* app_settings,
                        std::function<void()> on_persist = nullptr);

    Domain::GamePreviewState& getState() { return state_; }
    const Domain::GamePreviewState& getState() const { return state_; }

    // Session state save/restore for tab switching
    void saveState(AppLogic::EditorSession& session);
    void restoreState(const AppLogic::EditorSession& session);

private:
    void syncLightingFromSettings(const Services::ViewSettings& settings) noexcept;
    void applyPersistedProfile();
    void saveProfileToAppSettings(bool persist_now);
    bool ensureRendererAndFbo(Rendering::MapRenderer* renderer, int fbo_w, int fbo_h);

    // Implemented in IngameBoxToolbar.cpp
    void renderToolbar(Services::ViewSettings& settings,
                       const Domain::Position& cursor_pos,
                       Rendering::MapRenderer* renderer);
    void renderPlayerLightPopup();
    void renderPreviewLightPopup(Services::ViewSettings& settings);
    void renderViewportPopup();
    void renderPlayerSettingsPopup();

    // Implemented in IngameBoxWindow.cpp
    int pollKeyboardInput(Domain::ChunkedMap& map,
                          Services::ClientDataService* client_data,
                          int client_version,
                          bool image_hovered,
                          bool window_focused);
    void handleMouseInput(Domain::ChunkedMap& map,
                          Services::ClientDataService* client_data,
                          int client_version,
                          const Rendering::FramebufferCrop& crop,
                          float img_min_x, float img_min_y,
                          float disp_w, float disp_h,
                          bool image_hovered);
    void renderPlayerHud(const Domain::ChunkedMap& map,
                         const Rendering::FramebufferCrop& crop,
                         float img_min_x, float img_min_y,
                         float disp_w, float disp_h);
    void renderStatusBar(const Domain::Position& active_pos,
                         bool show_player,
                         float avail_width) const;

    bool is_open_ = false;
    bool first_render_ = true;
    bool last_image_hovered_ = false;
    bool last_window_focused_ = false;
    bool has_last_tick_ = false;

    Domain::GamePreviewState state_;

    std::unique_ptr<Rendering::Framebuffer> fbo_;
    std::unique_ptr<Rendering::IngamePreviewRenderer> renderer_;
    Rendering::MapRenderer* current_map_renderer_ = nullptr;

    std::chrono::steady_clock::time_point start_time_;
    std::chrono::steady_clock::time_point last_tick_;

    // Fixed-size press-order queue for Smart Walk orthogonal directions.
    std::array<uint8_t, 4> pressed_ortho_dirs_{};
    size_t pressed_ortho_count_ = 0;

    char nickname_buf_[64]{};
    OpenSetOutfitCallback on_open_set_outfit_;
    Services::AppSettings* app_settings_ = nullptr;
    std::function<void()> on_persist_profile_;
};

} // namespace UI
} // namespace MapEditor
