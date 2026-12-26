#include "UI/Windows/IngameBoxWindow.h"

#include "Core/Config.h"
#include "Core/CreatureHudLayout.h"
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

constexpr float kBarWidth = Core::CreatureHud::kBarWidth;
constexpr float kBarHeight = Core::CreatureHud::kBarHeight;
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

void drawOutlinedText(ImDrawList* dl, ImFont* font, float font_size,
                      const ImVec2& pos, ImU32 color, const char* text,
                      float outline_px = 1.0f) {
    constexpr ImU32 kOutline = IM_COL32(0, 0, 0, 255);
    for (const auto& [ox, oy] : Core::CreatureHud::kOutlineOffsets) {
        dl->AddText(font, font_size,
                    ImVec2(pos.x + ox * outline_px, pos.y + oy * outline_px),
                    kOutline, text);
    }
    dl->AddText(font, font_size, pos, color, text);
}

void drawStatusMeter(ImDrawList* dl, const ImVec2& pos, ImU32 fill_color,
                     float bar_w, float bar_h, float inset) {
    const ImVec2 end(pos.x + bar_w, pos.y + bar_h);
    dl->AddRectFilled(pos, end, IM_COL32(0, 0, 0, 255));
    dl->AddRectFilled(ImVec2(pos.x + inset, pos.y + inset),
                      ImVec2(end.x - inset, end.y - inset), fill_color);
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
        settings.preview_ambient_light = settings.preview_server_light_intensity;
    }
    state_.lighting_enabled = settings.preview_lighting_enabled;
    state_.server_light.intensity = static_cast<uint8_t>(std::clamp(settings.preview_server_light_intensity, 0, 255));
    state_.server_light.color = static_cast<uint8_t>(std::clamp(settings.preview_server_light_color, 0, 215));
    state_.client_ambient_percent = std::clamp(settings.preview_client_ambient_percent, 0, 100);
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

    const Domain::Position clamped_cursor{
        cursor_pos.x, cursor_pos.y,
        static_cast<int16_t>(std::clamp<int>(cursor_pos.z, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR))
    };

    renderToolbar(settings, clamped_cursor, renderer);
    ImGui::Separator();

    if (!state_.player.spawned) {
        GP::PreviewPlayerSimulator::teleportTo(state_, clamped_cursor);
        if (renderer_) renderer_->resetFloorFade();
        last_synced_cursor_ = clamped_cursor;
        has_last_synced_cursor_ = true;
    } else if (state_.sync_with_editor_camera &&
               (!has_last_synced_cursor_ || clamped_cursor != last_synced_cursor_)) {
        GP::PreviewPlayerSimulator::teleportTo(state_, clamped_cursor);
        last_synced_cursor_ = clamped_cursor;
        has_last_synced_cursor_ = true;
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
    const int held_dir = pollKeyboardInput(*map, client_data, client_version,
                                           last_image_hovered_, last_window_focused_);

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

    const Domain::ViewportConfig clean_vp = Domain::sanitizeViewportConfig(state_.viewport);
    const float scale = std::min(canvas_w / static_cast<float>(clean_vp.visible_width),
                                 canvas_h / static_cast<float>(clean_vp.visible_height));
    const float disp_w = std::max(1.0f, static_cast<float>(clean_vp.visible_width) * scale);
    const float disp_h = std::max(1.0f, static_cast<float>(clean_vp.visible_height) * scale);
    const float pad_x = (canvas_w - disp_w) * 0.5f;
    const float pad_y = (canvas_h - disp_h) * 0.5f;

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
            *map, state_, settings, disp_wi, disp_hi, effective_ticks, true);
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
        renderPlayerHud(*map, crop, img_min.x, img_min.y, disp_w, disp_h);
        handleMouseInput(*map, client_data, client_version, crop,
                         img_min.x, img_min.y, disp_w, disp_h, image_hovered);
        ImGui::SetCursorScreenPos(ImVec2(canvas_origin.x, canvas_origin.y + canvas_h));
    } else {
        last_image_hovered_ = false;
        last_window_focused_ = false;
        ImGui::TextColored(SC::WARNING, "Initializing preview...");
    }

    renderStatusBar(state_.player.pos, avail.x);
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
    const float ui_scale = Core::CreatureHud::sanitizeUiScale(ImGui::GetStyle().FontScaleDpi);
    const float bar_w = std::round(kBarWidth * ui_scale);
    const float bar_h = std::round(kBarHeight * ui_scale);
    const float bar_inset = std::max(1.0f, std::round(Core::CreatureHud::kHealthInset * ui_scale));
    const float bar_gap = std::max(1.0f, std::round(kBarGap * ui_scale));
    const float outline_px = std::max(1.0f, std::round(ui_scale));
    const float cx = img_min_x + anchor_x;
    const float head_anchor_y = img_min_y + anchor_y;
    float name_ref_y = head_anchor_y;

    if (player.show_bars) {
        const float bars_h = bar_h * 2.0f + bar_gap;
        const float bar_x = std::clamp(std::round(cx - bar_w * 0.5f), img_min_x + 1.0f,
                                       std::max(img_min_x + 1.0f, img_max.x - bar_w - 1.0f));
        const float hp_y = std::clamp(std::round(head_anchor_y - 2.0f * ui_scale - bars_h),
                                      img_min_y + 1.0f,
                                      std::max(img_min_y + 1.0f, img_max.y - bars_h - 1.0f));
        drawStatusMeter(dl, ImVec2(bar_x, hp_y), primary_col, bar_w, bar_h, bar_inset);
        drawStatusMeter(dl, ImVec2(bar_x, hp_y + bar_h + bar_gap), mana_col, bar_w, bar_h, bar_inset);
        name_ref_y = hp_y;
    }
    if (player.show_nameplate && !player.nickname.empty()) {
        Typography::ScopedFont scoped_font(Typography::Role::Small, Typography::Weight::Bold);
        ImFont* font = ImGui::GetFont();
        if (font) {
            const float font_size = ImGui::GetFontSize();
            const ImFontBaked* baked = font->GetFontBaked(font_size);
            const float ascent =
                baked ? Core::CreatureHud::scaleFontAscent(baked->Ascent, baked->Size, font_size)
                      : 0.0f;
            const ImVec2 text_sz = ImGui::CalcTextSize(player.nickname.c_str());
            const float pad_x = std::max(2.0f, outline_px);
            const float name_x = std::clamp(std::round(cx - text_sz.x * 0.5f), img_min_x + pad_x,
                                            std::max(img_min_x + pad_x, img_max.x - text_sz.x - pad_x));
            const float desired_y = Core::CreatureHud::computeNameTextTopY(
                name_ref_y, text_sz.y, ascent, ui_scale);
            const float name_y = std::clamp(desired_y, img_min_y + outline_px,
                                            std::max(img_min_y + outline_px, img_max.y - text_sz.y - outline_px));
            drawOutlinedText(dl, font, font_size, ImVec2(name_x, name_y), primary_col,
                             player.nickname.c_str(), outline_px);
        }
    }
    dl->PopClipRect();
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
