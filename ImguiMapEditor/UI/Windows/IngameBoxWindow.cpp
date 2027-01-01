#include "UI/Windows/IngameBoxWindow.h"

#include "Core/Config.h"
#include "Core/TextureHandle.h"
#include "Domain/ChunkedMap.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/GamePreview/PreviewPathfinder.h"
#include "Services/GamePreview/PreviewPlayerSimulator.h"
#include "Services/ViewSettings.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ImGuiTexture.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <imgui.h>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>

namespace MapEditor::UI {
namespace {

namespace SC = SemanticColors;
namespace GP = Services::GamePreview;

struct DirKeyTriple { ImGuiKey wasd; ImGuiKey arrow; ImGuiKey numpad; };
constexpr std::array<DirKeyTriple, 4> kDirKeys = {{
    {ImGuiKey_W, ImGuiKey_UpArrow, ImGuiKey_Keypad8},
    {ImGuiKey_D, ImGuiKey_RightArrow, ImGuiKey_Keypad6},
    {ImGuiKey_S, ImGuiKey_DownArrow, ImGuiKey_Keypad2},
    {ImGuiKey_A, ImGuiKey_LeftArrow, ImGuiKey_Keypad4}
}};

struct DiagKeyPair { ImGuiKey key; ImGuiKey numpad; uint8_t dir; };
constexpr std::array<DiagKeyPair, 4> kDiagKeys = {{
    {ImGuiKey_Q, ImGuiKey_Keypad7, GP::DIR_NORTHWEST},
    {ImGuiKey_E, ImGuiKey_Keypad9, GP::DIR_NORTHEAST},
    {ImGuiKey_Z, ImGuiKey_Keypad1, GP::DIR_SOUTHWEST},
    {ImGuiKey_C, ImGuiKey_Keypad3, GP::DIR_SOUTHEAST}
}};

bool isDirKeyDown(uint8_t dir) noexcept {
    const auto& k = kDirKeys[dir];
    return ImGui::IsKeyDown(k.wasd) || ImGui::IsKeyDown(k.arrow) || ImGui::IsKeyDown(k.numpad);
}

bool isDirKeyPressed(uint8_t dir) noexcept {
    const auto& k = kDirKeys[dir];
    return ImGui::IsKeyPressed(k.wasd, false) || ImGui::IsKeyPressed(k.arrow, false) ||
           ImGui::IsKeyPressed(k.numpad, false);
}

bool findDirectDiagonal(uint8_t& out_dir) noexcept {
    for (const auto& dk : kDiagKeys) {
        if (ImGui::IsKeyDown(dk.key) || ImGui::IsKeyDown(dk.numpad)) {
            out_dir = dk.dir;
            return true;
        }
    }
    return false;
}

} // namespace

IngameBoxWindow::IngameBoxWindow()
    : start_time_(std::chrono::steady_clock::now()), last_tick_(start_time_) {}

IngameBoxWindow::~IngameBoxWindow() = default;

void IngameBoxWindow::syncLightingFromSettings(Services::ViewSettings& settings) noexcept {
    if (settings.preview_light_sync_with_map) {
        settings.preview_server_light_intensity = std::clamp(settings.map_server_light_intensity, 0, 255);
        settings.preview_server_light_color = std::clamp(settings.map_server_light_color, 0, 215);
        settings.preview_client_ambient_percent = std::clamp(settings.map_client_ambient_percent, 0, 100);
    }
    state_.lighting_enabled = settings.preview_lighting_enabled;
    state_.server_light.intensity = static_cast<uint8_t>(std::clamp(settings.preview_server_light_intensity, 0, 255));
    state_.server_light.color = static_cast<uint8_t>(std::clamp(settings.preview_server_light_color, 0, 215));
    state_.client_ambient_percent = std::clamp(settings.preview_client_ambient_percent, 0, 100);
}

void IngameBoxWindow::setGpuContext(Rendering::GpuDevice* device,
                                    Rendering::GpuPipelineCache* pipelines,
                                    Rendering::GpuStagingRing* staging,
                                    Rendering::GpuFrameContext* frame_ctx) {
    if (gpu_device_ != device || pipeline_cache_ != pipelines ||
        staging_ring_ != staging) {
        resetRenderer();
    }
    gpu_device_ = device;
    pipeline_cache_ = pipelines;
    staging_ring_ = staging;
    frame_ctx_ = frame_ctx;
}

void IngameBoxWindow::resetRenderer() {
    if (renderer_) {
        renderer_->releaseGpuResources();
        renderer_.reset();
    }
    current_map_renderer_ = nullptr;
    current_sprite_manager_ = nullptr;
    current_client_data_ = nullptr;
    current_gpu_device_ = nullptr;
    current_pipeline_cache_ = nullptr;
    current_staging_ring_ = nullptr;
    has_last_tick_ = false;
    last_image_hovered_ = false;
    last_window_focused_ = false;
    pressed_ortho_count_ = 0;
}

void IngameBoxWindow::releaseGpuResources() {
    resetRenderer();
    gpu_device_ = nullptr;
    pipeline_cache_ = nullptr;
    staging_ring_ = nullptr;
    frame_ctx_ = nullptr;
}

bool IngameBoxWindow::ensureRenderer(Rendering::MapRenderer* renderer) {
    Rendering::GpuDevice* eff_device =
        gpu_device_ ? gpu_device_ : (renderer ? renderer->getGpuDevice() : nullptr);
    Rendering::GpuPipelineCache* eff_pipelines =
        pipeline_cache_ ? pipeline_cache_ : (renderer ? renderer->getPipelineCache() : nullptr);
    Rendering::GpuStagingRing* eff_staging =
        staging_ring_ ? staging_ring_ : (renderer ? renderer->getStagingRing() : nullptr);
    Services::SpriteManager* eff_sprite_manager =
        renderer ? renderer->getSpriteManager() : nullptr;
    const Services::ClientDataService* eff_client_data =
        renderer ? renderer->getClientData() : nullptr;

    if (!renderer_ || current_map_renderer_ != renderer ||
        current_sprite_manager_ != eff_sprite_manager ||
        current_client_data_ != eff_client_data ||
        current_gpu_device_ != eff_device ||
        current_pipeline_cache_ != eff_pipelines ||
        current_staging_ring_ != eff_staging) {
        if (!renderer || !renderer->getSpriteBatch() || !eff_sprite_manager ||
            !eff_client_data || !eff_device || !eff_device->isValid() ||
            !eff_pipelines || !eff_pipelines->isInitialized() ||
            !eff_staging || !eff_staging->isInitialized()) {
            if (renderer) spdlog::error("IngameBoxWindow: Failed to initialize renderer - missing resources");
            resetRenderer();
            return false;
        }
        if (renderer_) {
            renderer_->releaseGpuResources();
        }
        renderer_ = std::make_unique<Rendering::IngamePreviewRenderer>(
            *eff_device, *eff_pipelines, *eff_staging,
            *renderer->getSpriteBatch(), *eff_sprite_manager, eff_client_data);
        current_map_renderer_ = renderer;
        current_sprite_manager_ = eff_sprite_manager;
        current_client_data_ = eff_client_data;
        current_gpu_device_ = eff_device;
        current_pipeline_cache_ = eff_pipelines;
        current_staging_ring_ = eff_staging;
    }
    if (renderer_ && renderer) {
        renderer_->setClientVersion(renderer->getClientVersion());
    }
    return renderer_ != nullptr;
}

void IngameBoxWindow::openOutfitDialog(Rendering::MapRenderer* renderer) {
    if (!on_open_set_outfit_ || !renderer || !renderer->getClientData()) {
        return;
    }
    const Domain::PreviewPlayerProfile profile{
        state_.player.outfit,
        state_.player.nickname,
        state_.player.speed,
        state_.player.show_nameplate,
        state_.player.show_bars
    };
    on_open_set_outfit_(
        profile, renderer->getClientData(), renderer->getSpriteManager(),
        [this](const Domain::PreviewPlayerProfile& updated) {
            state_.player.outfit = updated.outfit;
            state_.player.nickname = updated.nickname;
            state_.player.speed = std::clamp(updated.speed, 10, 1500);
            state_.player.show_nameplate = updated.show_nameplate;
            state_.player.show_bars = updated.show_bars;
            saveProfileToAppSettings(true);
        });
}

void IngameBoxWindow::syncPlayerWithCursor(
    Domain::ChunkedMap* map, const Services::ClientDataService* client_data,
    const Domain::Position& cursor_pos) {
    const Domain::Position clamped_cursor{
        cursor_pos.x, cursor_pos.y,
        static_cast<int16_t>(std::clamp<int>(
            cursor_pos.z, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR))
    };

    if (!state_.player.spawned) {
        GP::PreviewPlayerSimulator::teleportTo(state_, clamped_cursor, map, client_data);
        if (renderer_) renderer_->resetFloorFade();
        last_synced_cursor_ = clamped_cursor;
        has_last_synced_cursor_ = true;
    } else if (state_.sync_with_editor_camera &&
               (!has_last_synced_cursor_ || clamped_cursor != last_synced_cursor_)) {
        GP::PreviewPlayerSimulator::teleportTo(state_, clamped_cursor, map, client_data);
        last_synced_cursor_ = clamped_cursor;
        has_last_synced_cursor_ = true;
    }
}

void IngameBoxWindow::render(Domain::ChunkedMap* map,
                             Rendering::MapRenderer* renderer,
                             Services::ViewSettings& settings,
                             const Domain::Position& cursor_pos,
                             bool* p_open,
                             const Rendering::AnimationTicks* anim_ticks) {
    if (p_open != nullptr) is_open_ = *p_open;
    if (!is_open_) {
        has_last_tick_ = false;
        last_image_hovered_ = false;
        last_window_focused_ = false;
        pressed_ortho_count_ = 0;
        return;
    }

    syncLightingFromSettings(settings);
    if (app_settings_) {
        state_.floor_fade.fade_duration_ms = std::clamp(app_settings_->previewFloorFadeMs, 0, 1000);
        state_.floor_fade.shadow_floor_intensity =
            std::clamp(app_settings_->previewUndergroundShadePercent, 0, 100);
    }
    state_.is_open = true;

    bool* open_ptr = p_open ? p_open : &is_open_;
    if (first_render_) {
        const Domain::ViewportConfig clean = Domain::sanitizeViewportConfig(state_.viewport);
        ImGui::SetNextWindowSize(
            ImVec2(static_cast<float>(clean.visible_width * Config::Rendering::TILE_DIMENSION) + 16.0f,
                   static_cast<float>(clean.visible_height * Config::Rendering::TILE_DIMENSION) + 96.0f),
            ImGuiCond_FirstUseEver);
        first_render_ = false;
    }

    if (!ImGui::Begin("Ingame Preview", open_ptr, ImGuiWindowFlags_NoNavInputs)) {
        if (p_open != nullptr) is_open_ = *p_open;
        state_.is_open = is_open_;
        ImGui::End();
        return;
    }
    if (p_open != nullptr) is_open_ = *p_open;
    state_.is_open = is_open_;

    const IngameBoxToolbarActions tb_actions = toolbar_view_.render(
        IngameBoxToolbarContext{
            .state = state_,
            .settings = settings,
            .can_open_outfit = static_cast<bool>(on_open_set_outfit_) &&
                               renderer != nullptr &&
                               renderer->getClientData() != nullptr,
        });
    if (tb_actions.sync_camera_enabled) {
        if (renderer_) renderer_->resetFloorFade();
        has_last_synced_cursor_ = false;
    }
    if (tb_actions.lighting_changed) {
        syncLightingFromSettings(settings);
    }
    if (tb_actions.open_outfit_requested) {
        openOutfitDialog(renderer);
    }
    ImGui::Separator();

    const Services::ClientDataService* client_data = renderer ? renderer->getClientData() : nullptr;
    syncPlayerWithCursor(map, client_data, cursor_pos);

    if (!map || !renderer) {
        has_last_tick_ = false;
        last_image_hovered_ = false;
        last_window_focused_ = false;
        ImGui::TextColored(SC::LABEL, "No map loaded");
        ImGui::End();
        return;
    }

    const int client_version = client_data ? client_data->getClientVersionNumber() : 0;

    // Poll keyboard before simulation & render for zero 1-frame input lag.
    const int held_dir = pollKeyboardInput(last_image_hovered_, last_window_focused_);

    const auto now = std::chrono::steady_clock::now();
    const int64_t dt_ms = has_last_tick_
        ? std::clamp<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now - last_tick_).count(), 0, 100)
        : 0;
    last_tick_ = now;
    has_last_tick_ = true;

    GP::PreviewPlayerSimulator::update(state_, *map, client_data, client_version, dt_ms, held_dir);

    Rendering::AnimationTicks effective_ticks;
    if (anim_ticks != nullptr) {
        effective_ticks = *anim_ticks;
    } else {
        const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - start_time_).count();
        effective_ticks = Rendering::AnimationTicks::calculate(
            settings.animate_items ? now_ms : 0, settings.animate_creatures ? now_ms : 0);
    }

    const float status_bar_h = ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y + 8.0f;
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float canvas_w = std::max(1.0f, avail.x);
    const float canvas_h = std::max(1.0f, avail.y - status_bar_h);

    if (renderPreviewCanvas(*map, renderer, client_data, client_version,
                            settings, effective_ticks, canvas_w, canvas_h)) {
        renderStatusBar(state_.player.pos, avail.x);
    }
    ImGui::End();
}

bool IngameBoxWindow::renderPreviewCanvas(
    Domain::ChunkedMap& map, Rendering::MapRenderer* renderer,
    const Services::ClientDataService* client_data, int client_version,
    Services::ViewSettings& settings,
    const Rendering::AnimationTicks& effective_ticks,
    float canvas_w, float canvas_h) {
    const Domain::ViewportConfig clean_vp = Domain::sanitizeViewportConfig(state_.viewport);
    const float scale = std::min(canvas_w / static_cast<float>(clean_vp.visible_width),
                                 canvas_h / static_cast<float>(clean_vp.visible_height));
    const float disp_w = std::max(1.0f, static_cast<float>(clean_vp.visible_width) * scale);
    const float disp_h = std::max(1.0f, static_cast<float>(clean_vp.visible_height) * scale);
    const float pad_x = (canvas_w - disp_w) * 0.5f;
    const float pad_y = (canvas_h - disp_h) * 0.5f;

    if (!ensureRenderer(renderer) || frame_ctx_ == nullptr ||
        frame_ctx_->commandBuffer() == nullptr) {
        ImGui::TextColored(SC::WARNING, "Initializing preview...");
        return false;
    }

    const ImVec2 fb_scale = ImGui::GetIO().DisplayFramebufferScale;
    const int disp_wi = std::max(1, static_cast<int>(std::lround(disp_w)));
    const int disp_hi = std::max(1, static_cast<int>(std::lround(disp_h)));
    const Rendering::FramebufferCrop crop = renderer_->renderGamePreviewToOwnedTarget(
        *frame_ctx_, map, state_, settings, disp_wi, disp_hi, effective_ticks, true,
        std::nullopt, fb_scale.x, fb_scale.y);
    const Core::TextureHandle tex_handle = renderer_->getOwnedTextureHandle();
    if (tex_handle.isValid()) {
        const ImVec2 canvas_origin = ImGui::GetCursorScreenPos();
        const ImVec2 canvas_max(canvas_origin.x + canvas_w, canvas_origin.y + canvas_h);
        ImGui::GetWindowDrawList()->AddRectFilled(canvas_origin, canvas_max, IM_COL32(16, 16, 18, 255));

        const ImVec2 img_min(canvas_origin.x + pad_x, canvas_origin.y + pad_y);
        ImGui::SetCursorScreenPos(img_min);
        UI::imageNearest(tex_handle, ImVec2(disp_w, disp_h),
                         ImVec2(crop.uv0_x, crop.uv0_y),
                         ImVec2(crop.uv1_x, crop.uv1_y));
        ImGui::SetCursorScreenPos(img_min);
        ImGui::InvisibleButton("##preview_canvas", ImVec2(disp_w, disp_h),
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);

        const bool image_hovered = ImGui::IsItemHovered();
        const bool window_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        last_image_hovered_ = image_hovered;
        last_window_focused_ = window_focused;
        const IngamePreviewHud::ViewportRect preview_rect{
            img_min.x, img_min.y, disp_w, disp_h};
        ImDrawList* draw_list = ImGui::GetWindowDrawList();
        const IngamePreviewHud::TileCoveredFn is_tile_covered =
            [r = renderer_.get(), map_ptr = &map,
             overrides = &state_.player.preview_overrides](const Domain::Position& pos) {
                return r && r->isTileCovered(*map_ptr, pos.x, pos.y, pos.z, overrides);
            };
        hud_.renderMapCreatures(draw_list, map, client_data, settings,
                                state_.player.pos, crop, preview_rect,
                                is_tile_covered);
        hud_.renderLocalPlayer(draw_list, state_.player, client_data,
                               crop, preview_rect, is_tile_covered);
        handleMouseInput(map, client_data, client_version, crop,
                         img_min.x, img_min.y, disp_w, disp_h, image_hovered);
        ImGui::SetCursorScreenPos(ImVec2(canvas_origin.x, canvas_origin.y + canvas_h));
    } else {
        last_image_hovered_ = false;
        last_window_focused_ = false;
        ImGui::TextColored(SC::WARNING, "Initializing preview...");
    }
    return true;
}

int IngameBoxWindow::pollKeyboardInput(bool image_hovered,
                                       bool window_focused) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool popup_open = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    if (io.WantTextInput || popup_open || (!window_focused && !image_hovered)) {
        pressed_ortho_count_ = 0;
        return -1;
    }
    if (window_focused) ImGui::SetNextFrameWantCaptureKeyboard(true);

    if (ImGui::IsKeyPressed(ImGuiKey_N, false) && !io.KeyCtrl) {
        state_.player.no_clip = !state_.player.no_clip;
    }
    if (state_.player.no_clip) {
        if (ImGui::IsKeyPressed(ImGuiKey_PageUp, true)) {
            GP::PreviewPlayerSimulator::changeFloorNoClip(state_, -1);
            return -1;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_PageDown, true)) {
            GP::PreviewPlayerSimulator::changeFloorNoClip(state_, +1);
            return -1;
        }
    }
    if (io.KeyCtrl) {
        pressed_ortho_count_ = 0;
        for (uint8_t d = 0; d <= GP::DIR_WEST; ++d) {
            if (isDirKeyPressed(d)) { GP::PreviewPlayerSimulator::turn(state_, d); break; }
        }
        return -1;
    }

    size_t write = 0;
    for (size_t i = 0; i < pressed_ortho_count_; ++i) {
        if (isDirKeyDown(pressed_ortho_dirs_[i])) pressed_ortho_dirs_[write++] = pressed_ortho_dirs_[i];
    }
    pressed_ortho_count_ = write;
    for (uint8_t d = 0; d <= GP::DIR_WEST; ++d) {
        if (!isDirKeyDown(d)) continue;
        bool listed = false;
        for (size_t i = 0; i < pressed_ortho_count_; ++i) {
            if (pressed_ortho_dirs_[i] == d) { listed = true; break; }
        }
        if (!listed && pressed_ortho_count_ < pressed_ortho_dirs_.size()) pressed_ortho_dirs_[pressed_ortho_count_++] = d;
    }

    uint8_t desired_dir = 0;
    bool has_move = findDirectDiagonal(desired_dir);
    if (!has_move) {
        const int dx = (isDirKeyDown(GP::DIR_EAST) ? 1 : 0) - (isDirKeyDown(GP::DIR_WEST) ? 1 : 0);
        const int dy = (isDirKeyDown(GP::DIR_SOUTH) ? 1 : 0) - (isDirKeyDown(GP::DIR_NORTH) ? 1 : 0);
        if (dx != 0 || dy != 0) { desired_dir = GP::directionFromDelta(dx, dy); has_move = true; }
        else if (pressed_ortho_count_ > 0) { desired_dir = pressed_ortho_dirs_[pressed_ortho_count_ - 1]; has_move = true; }
    }
    if (!has_move) return -1;
    state_.player.auto_walk_path.clear();
    state_.player.has_pending_rmb = false;
    return static_cast<int>(desired_dir);
}

void IngameBoxWindow::handleMouseInput(Domain::ChunkedMap& map,
                                       const Services::ClientDataService* client_data,
                                       int client_version,
                                       const Rendering::FramebufferCrop& crop,
                                       float img_min_x, float img_min_y,
                                       float disp_w, float disp_h,
                                       bool image_hovered) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool popup_open = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    if (io.WantTextInput || popup_open || !image_hovered || disp_w <= 0.0f || disp_h <= 0.0f) return;
    const float norm_u = std::clamp((io.MousePos.x - img_min_x) / disp_w, 0.0f, 0.999999f);
    const float norm_v = std::clamp((io.MousePos.y - img_min_y) / disp_h, 0.0f, 0.999999f);
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        ImGui::SetWindowFocus();
        const Domain::Position clicked = renderer_->screenToTile(norm_u, norm_v, state_.player.pos, crop);
        const Domain::Position goal = GP::projectClickToPlayerFloor(clicked, state_.player.pos.z);
        GP::PreviewPlayerSimulator::requestAutoWalk(state_, goal, map, client_data, client_version);
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        ImGui::SetWindowFocus();
        const Domain::Position clicked = renderer_->screenToTile(norm_u, norm_v, state_.player.pos, crop);
        GP::PreviewPlayerSimulator::requestRmbInteract(state_, clicked, map, client_data, client_version);
    }
}

void IngameBoxWindow::renderStatusBar(const Domain::Position& active_pos,
                                      float avail_width) const {
    static constexpr std::array<const char*, 4> kDirLabels = {"N", "E", "S", "W"};
    const char* dir_lbl = (state_.player.direction < kDirLabels.size())
                              ? kDirLabels[state_.player.direction]
                              : "S";
    ImGui::Separator();
    Typography::ScopedFont scoped_font(Typography::Role::Small);
    const std::string light_str = state_.lighting_enabled
        ? std::to_string(static_cast<int>(state_.server_light.intensity))
        : "Off";

    const int elev_px = static_cast<int>(std::lround(state_.player.current_elevation));
    const std::string status = (avail_width >= 520.0f)
        ? std::format("Pos: ({}, {}, {}) | Dir: {} | Elev: {}px | Light: {} | {}{}LMB: Walk | RMB: Use",
                      active_pos.x, active_pos.y, active_pos.z, dir_lbl,
                      elev_px, light_str,
                      state_.sync_with_editor_camera ? "Sync | " : "",
                      state_.player.no_clip ? "No-Clip | " : "")
        : std::format("({}, {}, {}) | {} | Light: {}{}{}",
                      active_pos.x, active_pos.y, active_pos.z, dir_lbl,
                      light_str, state_.sync_with_editor_camera ? " | Sync" : "",
                      state_.player.no_clip ? " | No-Clip" : "");
    ImGui::TextUnformatted(status.c_str());
}

void IngameBoxWindow::setAppSettings(Services::AppSettings* app_settings, std::function<void()> on_persist) {
    app_settings_ = app_settings;
    on_persist_profile_ = std::move(on_persist);
    applyPersistedProfile();
}

void IngameBoxWindow::applyPersistedProfile() {
    if (!app_settings_) return;
    state_.player.outfit = app_settings_->previewOutfit;
    state_.player.nickname = app_settings_->previewNickname;
    state_.player.speed = std::clamp(app_settings_->previewSpeed, 10, 1500);
    state_.player.show_nameplate = app_settings_->previewShowNameplate;
    state_.player.show_bars = app_settings_->previewShowBars;
    state_.floor_fade.fade_duration_ms = std::clamp(app_settings_->previewFloorFadeMs, 0, 1000);
    state_.floor_fade.shadow_floor_intensity =
        std::clamp(app_settings_->previewUndergroundShadePercent, 0, 100);
}

void IngameBoxWindow::saveProfileToAppSettings(bool persist_now) {
    if (!app_settings_) return;
    app_settings_->previewOutfit = state_.player.outfit;
    app_settings_->previewNickname = state_.player.nickname;
    app_settings_->previewSpeed = std::clamp(state_.player.speed, 10, 1500);
    app_settings_->previewShowNameplate = state_.player.show_nameplate;
    app_settings_->previewShowBars = state_.player.show_bars;
    app_settings_->previewFloorFadeMs = std::clamp(state_.floor_fade.fade_duration_ms, 0, 1000);
    app_settings_->previewUndergroundShadePercent =
        std::clamp(state_.floor_fade.shadow_floor_intensity, 0, 100);
    if (persist_now && on_persist_profile_) on_persist_profile_();
}

void IngameBoxWindow::saveState(Domain::IngamePreviewState& dst) {
    dst.initialized = true;
    state_.is_open = is_open_;
    dst.is_open = is_open_;
    dst.locked_x = state_.locked_pos.x;
    dst.locked_y = state_.locked_pos.y;
    dst.locked_z = state_.locked_pos.z;
    dst.width_tiles = state_.viewport.visible_width;
    dst.height_tiles = state_.viewport.visible_height;
    dst.game_state = state_;
    saveProfileToAppSettings(false);
}

void IngameBoxWindow::restoreState(const Domain::IngamePreviewState& src) {
    state_ = src.initialized ? src.game_state : Domain::GamePreviewState{};
    applyPersistedProfile();
    state_.viewport = Domain::sanitizeViewportConfig(state_.viewport);
    is_open_ = src.is_open;
    state_.is_open = is_open_;
    has_last_tick_ = false;
    has_last_synced_cursor_ = false;
    pressed_ortho_count_ = 0;
    if (renderer_) renderer_->resetFloorFade();
}

} // namespace MapEditor::UI
