#include "UI/Windows/IngameBoxWindow.h"

#include "Application/EditorSession.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/GamePreview/PreviewPathfinder.h"
#include "Services/GamePreview/PreviewPlayerSimulator.h"
#include "Services/ViewSettings.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <glad/glad.h>
#include <imgui.h>
#include <spdlog/spdlog.h>

namespace MapEditor::UI {
namespace {

namespace SC = SemanticColors;
namespace GP = Services::GamePreview;

constexpr float kBarWidth = 31.0f;
constexpr float kBarHeight = 4.0f;
constexpr float kBarGap = 1.0f;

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

const char* facingDirLabel(uint8_t dir) noexcept {
    static constexpr const char* kLabels[4] = {"N", "E", "S", "W"};
    return (dir < 4) ? kLabels[dir] : "S";
}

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

void drawOutlinedText(ImDrawList* dl, const ImVec2& pos, ImU32 color, const char* text) {
    constexpr ImU32 kOutline = IM_COL32(0, 0, 0, 255);
    dl->AddText(ImVec2(pos.x - 1.0f, pos.y), kOutline, text);
    dl->AddText(ImVec2(pos.x + 1.0f, pos.y), kOutline, text);
    dl->AddText(ImVec2(pos.x, pos.y - 1.0f), kOutline, text);
    dl->AddText(ImVec2(pos.x, pos.y + 1.0f), kOutline, text);
    dl->AddText(pos, color, text);
}

void drawStatusMeter(ImDrawList* dl, const ImVec2& pos, ImU32 fill_color) {
    const ImVec2 end(pos.x + kBarWidth, pos.y + kBarHeight);
    dl->AddRectFilled(pos, end, IM_COL32(0, 0, 0, 255));
    dl->AddRectFilled(ImVec2(pos.x + 1.0f, pos.y + 1.0f), ImVec2(end.x - 1.0f, end.y - 1.0f), fill_color);
}

} // namespace

IngameBoxWindow::IngameBoxWindow()
    : start_time_(std::chrono::steady_clock::now()), last_tick_(start_time_) {}

IngameBoxWindow::~IngameBoxWindow() = default;

void IngameBoxWindow::setFollowCursor(bool follow) {
    state_.control_mode = follow ? Domain::PreviewControlMode::FollowCursor
                                 : Domain::PreviewControlMode::PlayerWalk;
}

void IngameBoxWindow::syncLightingFromSettings(const Services::ViewSettings& settings) noexcept {
    state_.lighting_enabled = settings.preview_lighting_enabled;
    state_.server_light.intensity = static_cast<uint8_t>(std::clamp(settings.preview_server_light_intensity, 0, 255));
    state_.server_light.color = static_cast<uint8_t>(std::clamp(settings.preview_server_light_color, 0, 215));
    state_.client_ambient_percent = std::clamp(settings.preview_client_ambient_percent, 0, 100);
    state_.server_preset = detectWorldLightPreset(
        static_cast<int>(state_.server_light.intensity), static_cast<int>(state_.server_light.color));
}

bool IngameBoxWindow::ensureRendererAndFbo(Rendering::MapRenderer* renderer, int fbo_w, int fbo_h) {
    if (!fbo_) fbo_ = std::make_unique<Rendering::Framebuffer>();
    if (!renderer_ || current_map_renderer_ != renderer) {
        if (!renderer || !renderer->getSpriteBatch() || !renderer->getSpriteManager() ||
            !renderer->getClientData()) {
            if (renderer) spdlog::error("IngameBoxWindow: Failed to initialize renderer - missing resources");
            renderer_.reset();
            current_map_renderer_ = nullptr;
            return false;
        }
        renderer_ = std::make_unique<Rendering::IngamePreviewRenderer>(
            *renderer->getSpriteBatch(), *renderer->getSpriteManager(), renderer->getClientData());
        current_map_renderer_ = renderer;
    }
    if (fbo_w <= 0 || fbo_h <= 0) {
        return renderer_ != nullptr;
    }
    if (!fbo_->resize(fbo_w, fbo_h)) {
        spdlog::error("IngameBoxWindow: Failed to resize framebuffer to {}x{}", fbo_w, fbo_h);
        return false;
    }
    return fbo_->isValid();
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

    const Domain::Position clamped_cursor{
        cursor_pos.x, cursor_pos.y,
        static_cast<int16_t>(std::clamp<int>(cursor_pos.z, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR))
    };

    renderToolbar(settings, clamped_cursor, renderer);
    ImGui::Separator();

    const bool show_player = (state_.control_mode == Domain::PreviewControlMode::PlayerWalk);
    if (show_player && !state_.player.spawned) {
        GP::PreviewPlayerSimulator::teleportTo(state_, clamped_cursor);
        if (renderer_) renderer_->resetFloorFade();
    } else if (!show_player) {
        state_.locked_pos = clamped_cursor;
    }

    if (!map || !renderer) {
        has_last_tick_ = false;
        last_image_hovered_ = false;
        last_window_focused_ = false;
        ImGui::TextColored(SC::LABEL, "No map loaded");
        ImGui::End();
        return;
    }

    Services::ClientDataService* client_data = renderer->getClientData();
    const int client_version = client_data ? client_data->getClientVersionNumber() : 0;

    // Poll keyboard before simulation & render for zero 1-frame input lag.
    const int held_dir = show_player
        ? pollKeyboardInput(*map, client_data, client_version,
                            last_image_hovered_, last_window_focused_)
        : -1;

    const auto now = std::chrono::steady_clock::now();
    const int64_t dt_ms = has_last_tick_
        ? std::clamp<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now - last_tick_).count(), 0, 100)
        : 0;
    last_tick_ = now;
    has_last_tick_ = true;

    if (show_player) {
        GP::PreviewPlayerSimulator::update(state_, *map, client_data, client_version, dt_ms, held_dir);
    }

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

    const Domain::ViewportConfig clean_vp = Domain::sanitizeViewportConfig(state_.viewport);
    float disp_w = canvas_w, disp_h = canvas_h, pad_x = 0.0f, pad_y = 0.0f;
    if (clean_vp.aspect_mode == Domain::ViewportAspectMode::Classic) {
        const float scale = std::min(canvas_w / static_cast<float>(clean_vp.visible_width),
                                     canvas_h / static_cast<float>(clean_vp.visible_height));
        disp_w = std::max(1.0f, static_cast<float>(clean_vp.visible_width) * scale);
        disp_h = std::max(1.0f, static_cast<float>(clean_vp.visible_height) * scale);
        pad_x = (canvas_w - disp_w) * 0.5f;
        pad_y = (canvas_h - disp_h) * 0.5f;
    }

    if (!ensureRendererAndFbo(renderer, 0, 0)) {
        ImGui::TextColored(SC::WARNING, "Initializing preview...");
        ImGui::End();
        return;
    }

    const int disp_wi = std::max(1, static_cast<int>(std::lround(disp_w)));
    const int disp_hi = std::max(1, static_cast<int>(std::lround(disp_h)));
    if (ensureRendererAndFbo(renderer, disp_wi, disp_hi)) {
        GLint prev_viewport[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_VIEWPORT, prev_viewport);
        fbo_->bind();
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        const Rendering::FramebufferCrop crop = renderer_->renderGamePreviewToViewport(
            *map, state_, settings, disp_wi, disp_hi, effective_ticks, show_player);
        fbo_->unbind();
        glViewport(prev_viewport[0], prev_viewport[1], prev_viewport[2], prev_viewport[3]);

        const ImVec2 canvas_origin = ImGui::GetCursorScreenPos();
        const ImVec2 canvas_max(canvas_origin.x + canvas_w, canvas_origin.y + canvas_h);
        ImGui::GetWindowDrawList()->AddRectFilled(canvas_origin, canvas_max, IM_COL32(16, 16, 18, 255));

        const ImVec2 img_min(canvas_origin.x + pad_x, canvas_origin.y + pad_y);
        ImGui::SetCursorScreenPos(img_min);
        ImGui::Image((ImTextureID)(uintptr_t)fbo_->getTextureId(), ImVec2(disp_w, disp_h),
                     ImVec2(crop.uv0_x, crop.uv0_y), ImVec2(crop.uv1_x, crop.uv1_y));
        ImGui::SetCursorScreenPos(img_min);
        ImGui::InvisibleButton("##preview_canvas", ImVec2(disp_w, disp_h),
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);

        const bool image_hovered = ImGui::IsItemHovered();
        const bool window_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        last_image_hovered_ = image_hovered;
        last_window_focused_ = window_focused;
        if (show_player) {
            renderPlayerHud(*map, crop, img_min.x, img_min.y, disp_w, disp_h);
            handleMouseInput(*map, client_data, client_version, crop,
                             img_min.x, img_min.y, disp_w, disp_h, image_hovered);
        }
        ImGui::SetCursorScreenPos(ImVec2(canvas_origin.x, canvas_origin.y + canvas_h));
    } else {
        last_image_hovered_ = false;
        last_window_focused_ = false;
        ImGui::TextColored(SC::WARNING, "Initializing preview...");
    }

    renderStatusBar(show_player ? state_.player.pos : state_.locked_pos, show_player, avail.x);
    ImGui::End();
}

int IngameBoxWindow::pollKeyboardInput(Domain::ChunkedMap&,
                                       Services::ClientDataService*,
                                       int,
                                       bool image_hovered,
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
                                       Services::ClientDataService* client_data,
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

void IngameBoxWindow::renderPlayerHud(const Domain::ChunkedMap& map,
                                      const Rendering::FramebufferCrop& crop,
                                      float img_min_x, float img_min_y,
                                      float disp_w, float disp_h) {
    const auto& player = state_.player;
    if (!player.show_nameplate && !player.show_bars) return;

    float anchor_x = 0.0f, anchor_y = 0.0f;
    bool covered = false;
    if (!renderer_->getPlayerHudAnchor(player, player.pos, crop, disp_w, disp_h,
                                       anchor_x, anchor_y, covered, map)) {
        return;
    }

    const ImVec2 img_min(img_min_x, img_min_y);
    const ImVec2 img_max(img_min_x + disp_w, img_min_y + disp_h);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(img_min, img_max, true);

    const ImU32 primary_col = covered ? IM_COL32(96, 96, 96, 255) : IM_COL32(0, 188, 0, 255);
    const ImU32 mana_col = covered ? IM_COL32(96, 96, 96, 255) : IM_COL32(0, 96, 255, 255);
    const float cx = img_min_x + anchor_x;
    float y_bottom = img_min_y + anchor_y - 2.0f;

    if (player.show_bars) {
        const float bars_h = kBarHeight * 2.0f + kBarGap;
        const float bar_x = std::clamp(std::floor(cx - kBarWidth * 0.5f), img_min_x + 1.0f,
                                       std::max(img_min_x + 1.0f, img_max.x - kBarWidth - 1.0f));
        const float hp_y = std::clamp(std::floor(y_bottom - bars_h), img_min_y + 1.0f,
                                      std::max(img_min_y + 1.0f, img_max.y - bars_h - 1.0f));
        drawStatusMeter(dl, ImVec2(bar_x, hp_y), primary_col);
        drawStatusMeter(dl, ImVec2(bar_x, hp_y + kBarHeight + kBarGap), mana_col);
        y_bottom = hp_y - 2.0f;
    }
    if (player.show_nameplate && !player.nickname.empty()) {
        Typography::ScopedFont scoped_font(Typography::Role::Small);
        const ImVec2 text_sz = ImGui::CalcTextSize(player.nickname.c_str());
        const float name_x = std::clamp(std::floor(cx - text_sz.x * 0.5f), img_min_x + 2.0f,
                                        std::max(img_min_x + 2.0f, img_max.x - text_sz.x - 2.0f));
        const float name_y = std::clamp(std::floor(y_bottom - text_sz.y), img_min_y + 1.0f,
                                        std::max(img_min_y + 1.0f, img_max.y - text_sz.y - 1.0f));
        drawOutlinedText(dl, ImVec2(name_x, name_y), primary_col, player.nickname.c_str());
    }
    dl->PopClipRect();
}

void IngameBoxWindow::renderStatusBar(const Domain::Position& active_pos,
                                      bool show_player, float avail_width) const {
    ImGui::Separator();
    Typography::ScopedFont scoped_font(Typography::Role::Small);
    const char* light_label = state_.lighting_enabled ? worldLightPresetName(state_.server_preset) : "Off";

    std::string status;
    if (show_player) {
        const int elev_px = static_cast<int>(std::lround(state_.player.current_elevation));
        status = (avail_width >= 520.0f)
            ? std::format("Pos: ({}, {}, {}) | Dir: {} | Elev: {}px | Light: {}/{} | {}LMB: Walk | RMB: Use",
                          active_pos.x, active_pos.y, active_pos.z, facingDirLabel(state_.player.direction),
                          elev_px, light_label, static_cast<int>(state_.server_light.intensity),
                          state_.player.no_clip ? "No-Clip | " : "")
            : std::format("({}, {}, {}) | {} | Light: {}{}",
                          active_pos.x, active_pos.y, active_pos.z, facingDirLabel(state_.player.direction),
                          light_label, state_.player.no_clip ? " | No-Clip" : "");
    } else {
        status = std::format("Cam: ({}, {}, {}) | Light: {}/{} | Follow Cursor",
                             active_pos.x, active_pos.y, active_pos.z,
                             light_label, static_cast<int>(state_.server_light.intensity));
    }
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
}

void IngameBoxWindow::saveProfileToAppSettings(bool persist_now) {
    if (!app_settings_) return;
    app_settings_->previewOutfit = state_.player.outfit;
    app_settings_->previewNickname = state_.player.nickname;
    app_settings_->previewSpeed = std::clamp(state_.player.speed, 10, 1500);
    if (persist_now && on_persist_profile_) on_persist_profile_();
}

void IngameBoxWindow::saveState(AppLogic::EditorSession& session) {
    auto& dst = session.getIngamePreviewState();
    dst.initialized = true;
    state_.is_open = is_open_;
    dst.is_open = is_open_;
    dst.follow_cursor = isFollowingCursor();
    dst.locked_x = state_.locked_pos.x;
    dst.locked_y = state_.locked_pos.y;
    dst.locked_z = state_.locked_pos.z;
    dst.width_tiles = state_.viewport.visible_width;
    dst.height_tiles = state_.viewport.visible_height;
    dst.game_state = state_;
    saveProfileToAppSettings(false);
}

void IngameBoxWindow::restoreState(const AppLogic::EditorSession& session) {
    const auto& src = session.getIngamePreviewState();
    state_ = src.initialized ? src.game_state : Domain::GamePreviewState{};
    applyPersistedProfile();
    state_.viewport = Domain::sanitizeViewportConfig(state_.viewport);
    is_open_ = src.is_open;
    state_.is_open = is_open_;
    has_last_tick_ = false;
    pressed_ortho_count_ = 0;
    if (renderer_) renderer_->resetFloorFade();
}

} // namespace MapEditor::UI
