#pragma once

#include "Domain/GamePreviewState.h"
#include "Domain/LightingSettings.h"
#include "Domain/Position.h"
#include "UI/Windows/IngameBoxToolbarView.h"
#include "UI/Windows/IngamePreviewHud.h"
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
} // namespace Domain

namespace Rendering {
struct AnimationTicks;
struct FramebufferCrop;
class GpuDevice;
class GpuFrameContext;
class GpuPipelineCache;
class GpuStagingRing;
class IngamePreviewRenderer;
class MapRenderer;
} // namespace Rendering

namespace Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
struct ViewSettings;
} // namespace Services

namespace UI {

/**
 * Floating OTClient-parity Ingame Preview window with always-on controllable
 * explorer player, optional editor-camera sync, lighting controls, and viewport sizing.
 */
class IngameBoxWindow {
public:
    using OpenSetOutfitCallback = std::function<void(
        const Domain::PreviewPlayerProfile&,
        const Services::ClientDataService*,
        Services::SpriteManager*,
        std::function<void(const Domain::PreviewPlayerProfile&)>)>;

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

    void setOpenSetOutfitCallback(OpenSetOutfitCallback cb) {
        on_open_set_outfit_ = std::move(cb);
    }

    void setAppSettings(Services::AppSettings* app_settings,
                        std::function<void()> on_persist = nullptr);
    void setGpuContext(Rendering::GpuDevice* device,
                       Rendering::GpuPipelineCache* pipelines,
                       Rendering::GpuStagingRing* staging,
                       Rendering::GpuFrameContext* frame_ctx);
    void resetRenderer();
    void releaseGpuResources();

    Domain::GamePreviewState& getState() { return state_; }
    const Domain::GamePreviewState& getState() const { return state_; }

    // Session state save/restore for tab switching
    void saveState(Domain::IngamePreviewState& state);
    void restoreState(const Domain::IngamePreviewState& state);

private:
    void syncLightingFromSettings(Services::ViewSettings& settings) noexcept;
    void applyPersistedProfile();
    void saveProfileToAppSettings(bool persist_now);
    bool ensureRenderer(Rendering::MapRenderer* renderer);
    void openOutfitDialog(Rendering::MapRenderer* renderer);
    void syncPlayerWithCursor(Domain::ChunkedMap* map,
                              const Services::ClientDataService* client_data,
                              const Domain::Position& cursor_pos);
    bool renderPreviewCanvas(Domain::ChunkedMap& map,
                             Rendering::MapRenderer* renderer,
                             const Services::ClientDataService* client_data,
                             int client_version,
                             Services::ViewSettings& settings,
                             const Rendering::AnimationTicks& effective_ticks,
                             float canvas_w, float canvas_h);
    int pollKeyboardInput(bool image_hovered, bool window_focused);
    void handleMouseInput(Domain::ChunkedMap& map,
                          const Services::ClientDataService* client_data,
                          int client_version,
                          const Rendering::FramebufferCrop& crop,
                          float img_min_x, float img_min_y,
                          float disp_w, float disp_h,
                          bool image_hovered);
    void renderStatusBar(const Domain::Position& active_pos,
                         float avail_width) const;

    bool is_open_ = false;
    bool first_render_ = true;
    bool last_image_hovered_ = false;
    bool last_window_focused_ = false;
    bool has_last_tick_ = false;
    bool has_last_synced_cursor_ = false;
    Domain::Position last_synced_cursor_{0, 0, 7};

    Domain::GamePreviewState state_;

    std::unique_ptr<Rendering::IngamePreviewRenderer> renderer_;
    Rendering::MapRenderer* current_map_renderer_ = nullptr;
    Services::SpriteManager* current_sprite_manager_ = nullptr;
    const Services::ClientDataService* current_client_data_ = nullptr;
    Rendering::GpuDevice* gpu_device_ = nullptr;
    Rendering::GpuPipelineCache* pipeline_cache_ = nullptr;
    Rendering::GpuStagingRing* staging_ring_ = nullptr;
    Rendering::GpuFrameContext* frame_ctx_ = nullptr;
    Rendering::GpuDevice* current_gpu_device_ = nullptr;
    Rendering::GpuPipelineCache* current_pipeline_cache_ = nullptr;
    Rendering::GpuStagingRing* current_staging_ring_ = nullptr;
    IngameBoxToolbarView toolbar_view_;
    IngamePreviewHud hud_;

    std::chrono::steady_clock::time_point start_time_;
    std::chrono::steady_clock::time_point last_tick_;

    // Fixed-size press-order queue for Smart Walk orthogonal directions.
    std::array<uint8_t, 4> pressed_ortho_dirs_{};
    size_t pressed_ortho_count_ = 0;

    OpenSetOutfitCallback on_open_set_outfit_;
    Services::AppSettings* app_settings_ = nullptr;
    std::function<void()> on_persist_profile_;
};

} // namespace UI
} // namespace MapEditor
