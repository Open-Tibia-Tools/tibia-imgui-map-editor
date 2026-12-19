#include "UI/Windows/IngameBoxWindow.h"

#include "Domain/GamePreviewState.h"
#include "Domain/LightingSettings.h"
#include "Rendering/Light/LightColorPalette.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Services/GamePreview/PreviewPlayerSimulator.h"
#include "Services/ViewSettings.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <imgui.h>
#include <string>

namespace MapEditor::UI {
namespace {

namespace SC = SemanticColors;

template <typename EnumT>
struct EnumOption {
    EnumT value;
    const char* label;
};

constexpr std::array<Domain::WorldLightPreset, 5> kSelectableWorldPresets = {
    Domain::WorldLightPreset::FullDay, Domain::WorldLightPreset::Morning,
    Domain::WorldLightPreset::Sunset, Domain::WorldLightPreset::Night,
    Domain::WorldLightPreset::PitchBlack
};

constexpr std::array<EnumOption<Domain::WorldLightPreset>, 6> kAllWorldPresets = {{
    {Domain::WorldLightPreset::FullDay, "Full Day"}, {Domain::WorldLightPreset::Morning, "Morning"},
    {Domain::WorldLightPreset::Sunset, "Sunset"}, {Domain::WorldLightPreset::Night, "Night"},
    {Domain::WorldLightPreset::PitchBlack, "Pitch Black"}, {Domain::WorldLightPreset::Custom, "Custom"}
}};
constexpr std::array<EnumOption<Domain::PlayerLightConfig::Preset>, 6> kPlayerLightPresets = {{
    {Domain::PlayerLightConfig::Preset::Off, "Off"}, {Domain::PlayerLightConfig::Preset::UtevoLux, "Utevo Lux (6)"},
    {Domain::PlayerLightConfig::Preset::UtevoGranLux, "Utevo Gran Lux (8)"}, {Domain::PlayerLightConfig::Preset::UtevoVisLux, "Utevo Vis Lux (9)"},
    {Domain::PlayerLightConfig::Preset::Torch, "Torch (7, Orange)"}, {Domain::PlayerLightConfig::Preset::Custom, "Custom"}
}};
constexpr std::array<EnumOption<Domain::ViewportAspectMode>, 3> kAspectModes = {{
    {Domain::ViewportAspectMode::Classic, "Classic"}, {Domain::ViewportAspectMode::FillCrop, "Fill + Crop"}, {Domain::ViewportAspectMode::Widescreen, "Widescreen"}
}};
constexpr std::array<EnumOption<Domain::FloorViewMode>, 5> kFloorViewModes = {{
    {Domain::FloorViewMode::Fade, "Fade"}, {Domain::FloorViewMode::Normal, "Normal"}, {Domain::FloorViewMode::Locked, "Locked"},
    {Domain::FloorViewMode::Always, "Always"}, {Domain::FloorViewMode::AlwaysTransparent, "Always Transparent"}
}};

struct ViewportPreset { const char* label; int width; int height; };
constexpr std::array<ViewportPreset, 4> kViewportPresets = {{
    {"15x11", 15, 11}, {"17x13", 17, 13}, {"19x15", 19, 15}, {"21x15", 21, 15}
}};

struct SpeedPreset { const char* label; int32_t speed; };
constexpr std::array<SpeedPreset, 6> kSpeedPresets = {{
    {"Lvl 1 (220)", 220}, {"Lvl 50 (318)", 318}, {"Lvl 100 (418)", 418},
    {"Lvl 200 (618)", 618}, {"Haste (650)", 650}, {"GM (1000)", 1000}
}};

template <typename T, size_t N>
const char* findEnumLabel(const std::array<EnumOption<T>, N>& opts, T value, const char* fallback) noexcept {
    for (const auto& opt : opts) {
        if (opt.value == value) return opt.label;
    }
    return fallback;
}

template <typename T, size_t N>
bool renderEnumCombo(const char* id, float width, const std::array<EnumOption<T>, N>& opts,
                     T& value, const char* fallback) {
    bool changed = false;
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo(id, findEnumLabel(opts, value, fallback))) {
        for (size_t i = 0; i < N; ++i) {
            const bool selected = (value == opts[i].value);
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(opts[i].label, selected)) {
                value = opts[i].value;
                changed = true;
            }
            if (selected) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return changed;
}

bool renderSquareIconButton(const char* icon_with_id, const char* tooltip,
                            bool active, const ImVec4& active_color, bool disabled = false) {
    const float sz = ImGui::GetFrameHeight();
    if (disabled) ImGui::BeginDisabled(true);
    if (active) {
        ImGui::PushStyleColor(ImGuiCol_Button, active_color);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(active_color, 0.08f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(active_color, 0.08f));
        ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(active_color));
    }
    const bool clicked = ImGui::Button(icon_with_id, ImVec2(sz, sz));
    if (active) ImGui::PopStyleColor(4);
    if (disabled) ImGui::EndDisabled();
    Utils::SetTooltipOnHover(tooltip, ImGuiHoveredFlags_AllowWhenDisabled);
    return clicked;
}

void copyNicknameToBuffer(const std::string& nickname, char* buf, size_t buf_size) noexcept {
    if (!buf || buf_size == 0) return;
    const size_t n = std::min(nickname.size(), buf_size - 1);
    std::memcpy(buf, nickname.data(), n);
    buf[n] = '\0';
}

void stepViewport(Domain::ViewportConfig& vp, int dw, int dh) noexcept {
    if (dw != 0 && vp.aspect_mode == Domain::ViewportAspectMode::Widescreen) {
        vp.aspect_mode = Domain::ViewportAspectMode::Classic;
    }
    vp.visible_width += dw;
    vp.visible_height += dh;
    vp = Domain::sanitizeViewportConfig(vp);
}

void renderViewportSteppers(Domain::ViewportConfig& vp, const char* id_prefix, bool compact_toolbar) {
    ImGui::PushID(id_prefix);
    auto stepBtn = [&](const char* icon, const char* tip, bool disabled, int dw, int dh) {
        if (renderSquareIconButton(icon, tip, false, SC::INFO, disabled)) stepViewport(vp, dw, dh);
    };
    const bool w_min = (vp.visible_width <= 3), w_max = (vp.visible_width >= 31);
    const bool h_min = (vp.visible_height <= 3), h_max = (vp.visible_height >= 23);
    if (!compact_toolbar) { ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted("W:"); ImGui::SameLine(); }
    stepBtn(ICON_FA_MINUS "##w-", w_min ? "Minimum viewport width (3)" : "Decrease viewport width", w_min, -2, 0);
    ImGui::SameLine(); ImGui::AlignTextToFramePadding(); ImGui::Text("%2d", vp.visible_width); ImGui::SameLine();
    stepBtn(ICON_FA_PLUS "##w+", w_max ? "Maximum viewport width (31)" : "Increase viewport width", w_max, +2, 0);
    ImGui::SameLine(0.0f, compact_toolbar ? 4.0f : 12.0f); ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(compact_toolbar ? "x" : "H:"); ImGui::SameLine();
    stepBtn(ICON_FA_MINUS "##h-", h_min ? "Minimum viewport height (3)" : "Decrease viewport height", h_min, 0, -2);
    ImGui::SameLine(); ImGui::AlignTextToFramePadding(); ImGui::Text("%2d", vp.visible_height); ImGui::SameLine();
    stepBtn(ICON_FA_PLUS "##h+", h_max ? "Maximum viewport height (23)" : "Increase viewport height", h_max, 0, +2);
    ImGui::PopID();
}

} // namespace

const char* worldLightPresetName(Domain::WorldLightPreset preset) noexcept {
    return findEnumLabel(kAllWorldPresets, preset, "Custom");
}

Domain::WorldLightPreset detectWorldLightPreset(int intensity, int color) noexcept {
    for (const auto preset : kSelectableWorldPresets) {
        const Domain::WorldLight wl = Domain::worldLightForPreset(preset);
        if (intensity == static_cast<int>(wl.intensity) && color == static_cast<int>(wl.color)) {
            return preset;
        }
    }
    return Domain::WorldLightPreset::Custom;
}

bool renderWorldLightPresetCombo(const char* id, int& intensity, int& color,
                                 Domain::WorldLightPreset* out_preset) {
    Domain::WorldLightPreset current = detectWorldLightPreset(intensity, color);
    const bool changed = renderEnumCombo(id, 0.0f, kAllWorldPresets, current, "Custom");
    if (changed && current != Domain::WorldLightPreset::Custom) {
        const Domain::WorldLight wl = Domain::worldLightForPreset(current);
        intensity = static_cast<int>(wl.intensity);
        color = static_cast<int>(wl.color);
    }
    if (out_preset) *out_preset = current;
    return changed;
}

bool renderLightColorPaletteGrid(const char* id, int& color_index) {
    color_index = std::clamp(color_index, 0, 215);
    bool changed = false;

    ImGui::PushID(id);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 2.0f));
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    constexpr int kCols = 18;
    constexpr float kSwatchSz = 14.0f;

    for (int idx = 0; idx < 216; ++idx) {
        if ((idx % kCols) != 0) ImGui::SameLine();
        uint8_t r8 = 0, g8 = 0, b8 = 0;
        Rendering::LightColorPalette::from8bit(static_cast<uint8_t>(idx), r8, g8, b8);
        ImGui::PushID(idx);
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        if (ImGui::ColorButton("##sw", ImVec4(r8 / 255.0f, g8 / 255.0f, b8 / 255.0f, 1.0f),
                               ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop |
                                   ImGuiColorEditFlags_NoBorder,
                               ImVec2(kSwatchSz, kSwatchSz))) {
            color_index = idx;
            changed = true;
        }
        if (idx == color_index) {
            draw_list->AddRect(p0, ImVec2(p0.x + kSwatchSz, p0.y + kSwatchSz),
                               IM_COL32(255, 200, 0, 255), 0.0f, 0, 2.0f);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Color %d (RGB %u, %u, %u)", idx,
                              static_cast<unsigned>(r8), static_cast<unsigned>(g8), static_cast<unsigned>(b8));
        }
        ImGui::PopID();
    }
    ImGui::PopStyleVar();

    ImGui::Spacing();
    ImGui::SetNextItemWidth(110.0f);
    if (ImGui::InputInt("Index##light_idx", &color_index, 1, 6)) {
        color_index = std::clamp(color_index, 0, 215);
        changed = true;
    }
    ImGui::PopID();
    return changed;
}

bool renderLightColorSwatchButton(const char* button_id, const char* popup_id,
                                  int& color_index, float size) {
    color_index = std::clamp(color_index, 0, 215);
    float r = 1.0f, g = 1.0f, b = 1.0f;
    Rendering::LightColorPalette::from8bitFloat(static_cast<uint8_t>(color_index), r, g, b);

    if (ImGui::ColorButton(button_id, ImVec4(r, g, b, 1.0f),
                           ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop,
                           ImVec2(size, size))) {
        ImGui::OpenPopup(popup_id);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Light Color (%d) - click to pick from 6x6x6 palette", color_index);
    }

    bool changed = false;
    if (ImGui::BeginPopup(popup_id)) {
        ImGui::TextUnformatted("Tibia 6x6x6 Light Color (0-215)");
        ImGui::Separator();
        changed = renderLightColorPaletteGrid("grid", color_index);
        ImGui::EndPopup();
    }
    return changed;
}

void IngameBoxWindow::renderToolbar(Services::ViewSettings& settings,
                                    const Domain::Position& cursor_pos,
                                    Rendering::MapRenderer* renderer) {
    const bool is_player_mode = (state_.control_mode == Domain::PreviewControlMode::PlayerWalk);

    if (renderSquareIconButton(
            is_player_mode ? ICON_FA_PERSON_WALKING "##mode" : ICON_FA_CROSSHAIRS "##mode",
            is_player_mode
                ? "Mode: Controllable Player (click to switch to Follow Editor Cursor)"
                : "Mode: Follow Editor Cursor (click to switch to Controllable Player)",
            is_player_mode, SC::SAVED)) {
        if (is_player_mode) {
            state_.control_mode = Domain::PreviewControlMode::FollowCursor;
            state_.locked_pos = cursor_pos;
        } else {
            state_.control_mode = Domain::PreviewControlMode::PlayerWalk;
            if (!state_.player.spawned) {
                Services::GamePreview::PreviewPlayerSimulator::teleportTo(state_, cursor_pos);
                if (renderer_) renderer_->resetFloorFade();
            }
        }
    }

    ImGui::SameLine();
    if (renderSquareIconButton(ICON_FA_LOCATION_CROSSHAIRS "##tp_cam",
                               "Teleport Player to Editor Camera Center", false, SC::INFO)) {
        state_.control_mode = Domain::PreviewControlMode::PlayerWalk;
        Services::GamePreview::PreviewPlayerSimulator::teleportTo(state_, cursor_pos);
        if (renderer_) renderer_->resetFloorFade();
    }

    ImGui::SameLine();
    const bool can_set_outfit = on_open_set_outfit_ && renderer && renderer->getClientData();
    if (renderSquareIconButton(
            ICON_FA_SHIRT "##outfit",
            can_set_outfit ? "Set Player Outfit..."
                           : "Set Player Outfit (unavailable: no client data or dialog wired)",
            false, SC::INFO, !can_set_outfit)) {
        on_open_set_outfit_(state_.player.outfit, renderer->getClientData(),
                            renderer->getSpriteManager(),
                            [this](const Domain::Outfit& updated) {
                                state_.player.outfit = updated;
                                saveProfileToAppSettings(true);
                            });
    }

    ImGui::SameLine();
    const bool pl_active =
        (state_.player.light.preset != Domain::PlayerLightConfig::Preset::Off) &&
        (Domain::playerLightForConfig(state_.player.light).intensity > 0);
    if (renderSquareIconButton(ICON_FA_LIGHTBULB "##pl_light",
                               "Player Light (Utevo Lux / Torch / Custom)", pl_active, SC::GOLD)) {
        ImGui::OpenPopup("##player_light_popup");
    }

    ImGui::SameLine();
    const bool dark_preview = settings.preview_lighting_enabled &&
                              settings.preview_server_light_intensity < 140;
    if (renderSquareIconButton(dark_preview ? ICON_FA_MOON "##prv_light" : ICON_FA_SUN "##prv_light",
                               "Preview Lighting (independent of Main Map)",
                               settings.preview_lighting_enabled, SC::INFO)) {
        ImGui::OpenPopup("##preview_light_popup");
    }

    ImGui::SameLine();
    if (renderSquareIconButton(ICON_FA_EXPAND "##viewport",
                               "Viewport Size, Aspect Mode & Floor Fade", false, SC::INFO)) {
        ImGui::OpenPopup("##viewport_popup");
    }

    ImGui::SameLine();
    if (renderSquareIconButton(ICON_FA_USER_GEAR "##pl_cfg",
                               "Player Settings (Nickname, Speed, HUD, Elevation)", false, SC::INFO)) {
        copyNicknameToBuffer(state_.player.nickname, nickname_buf_, sizeof(nickname_buf_));
        ImGui::OpenPopup("##player_settings_popup");
    }

    ImGui::SameLine();
    if (renderSquareIconButton(
            ICON_FA_GHOST "##noclip",
            state_.player.no_clip ? "No-Clip: ON (N to toggle | PgUp/PgDn to change floor)"
                                  : "No-Clip: OFF (N to toggle | PgUp/PgDn to change floor)",
            state_.player.no_clip, SC::WARNING)) {
        state_.player.no_clip = !state_.player.no_clip;
    }
    if (ImGui::GetContentRegionAvail().x >= 175.0f) {
        ImGui::SameLine(); ImGui::AlignTextToFramePadding(); ImGui::TextDisabled("|"); ImGui::SameLine();
    }
    renderViewportSteppers(state_.viewport, "tb", true);

    renderPlayerLightPopup();
    renderPreviewLightPopup(settings);
    renderViewportPopup();
    renderPlayerSettingsPopup();
}

void IngameBoxWindow::renderPlayerLightPopup() {
    if (!ImGui::BeginPopup("##player_light_popup")) return;
    ImGui::TextUnformatted("Player Light");
    ImGui::Separator();

    auto& cfg = state_.player.light;
    const auto prev_preset = cfg.preset;
    if (renderEnumCombo("Preset##pl_preset", 170.0f, kPlayerLightPresets, cfg.preset, "Off") &&
        cfg.preset == Domain::PlayerLightConfig::Preset::Custom &&
        prev_preset != Domain::PlayerLightConfig::Preset::Custom) {
        Domain::PlayerLightConfig old_cfg = cfg;
        old_cfg.preset = prev_preset;
        const Domain::WorldLight wl = Domain::playerLightForConfig(old_cfg);
        cfg.custom_intensity = std::clamp<uint8_t>(wl.intensity, 0, 15);
        cfg.custom_color = std::clamp<uint8_t>(wl.color, 0, 215);
    }

    const Domain::WorldLight current = Domain::playerLightForConfig(cfg);
    int intensity = std::clamp<int>(current.intensity, 0, 15);
    int color = std::clamp<int>(current.color, 0, 215);
    ImGui::SetNextItemWidth(170.0f);
    const bool int_changed = ImGui::SliderInt("Intensity##pl_int", &intensity, 0, 15);
    ImGui::Spacing();
    const bool col_changed = renderLightColorPaletteGrid("pl_color", color);
    if (int_changed || col_changed) {
        cfg.preset = Domain::PlayerLightConfig::Preset::Custom;
        cfg.custom_intensity = static_cast<uint8_t>(intensity);
        cfg.custom_color = static_cast<uint8_t>(color);
    }
    ImGui::EndPopup();
}

void IngameBoxWindow::renderPreviewLightPopup(Services::ViewSettings& settings) {
    if (!ImGui::BeginPopup("##preview_light_popup")) return;
    ImGui::TextUnformatted("Preview Lighting");
    ImGui::Separator();

    ImGui::Checkbox("Enable Lighting##prv_en", &settings.preview_lighting_enabled);
    ImGui::SetNextItemWidth(160.0f);
    if (renderWorldLightPresetCombo("Server Light##prv_preset",
                                    settings.preview_server_light_intensity,
                                    settings.preview_server_light_color)) {
        settings.preview_ambient_light = settings.preview_server_light_intensity;
    }
    ImGui::SetNextItemWidth(160.0f);
    if (ImGui::SliderInt("Intensity##prv_int", &settings.preview_server_light_intensity, 0, 255)) {
        settings.preview_ambient_light = settings.preview_server_light_intensity;
    }

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Color:");
    ImGui::SameLine();
    renderLightColorSwatchButton("##prv_col_sw", "##prv_col_grid_pop",
                                 settings.preview_server_light_color, ImGui::GetFrameHeight());
    ImGui::SameLine();
    ImGui::Text("(%d)", settings.preview_server_light_color);

    ImGui::SetNextItemWidth(160.0f);
    ImGui::SliderInt("Client Ambient##prv_cli", &settings.preview_client_ambient_percent, 0, 100, "%d%%");
    Utils::SetTooltipOnHover(
        "Raises minimum ambient brightness without changing server light (underground ignores server light).");

    ImGui::Separator();
    if (ImGui::Button(ICON_FA_ARROWS_ROTATE " Sync with Map")) {
        settings.preview_lighting_enabled = settings.map_lighting_enabled;
        settings.preview_server_light_intensity = std::clamp(settings.map_server_light_intensity, 0, 255);
        settings.preview_server_light_color = std::clamp(settings.map_server_light_color, 0, 215);
        settings.preview_client_ambient_percent = std::clamp(settings.map_client_ambient_percent, 0, 100);
        settings.preview_ambient_light = settings.preview_server_light_intensity;
    }
    Utils::SetTooltipOnHover("Copy Main Map lighting settings into Ingame Preview");
    syncLightingFromSettings(settings);
    ImGui::EndPopup();
}

void IngameBoxWindow::renderViewportPopup() {
    if (!ImGui::BeginPopup("##viewport_popup")) return;
    ImGui::TextUnformatted("Viewport & Floor Fade");
    ImGui::Separator();

    auto& vp = state_.viewport;
    ImGui::TextUnformatted("Presets:");
    for (size_t i = 0; i < kViewportPresets.size(); ++i) {
        if (i > 0) ImGui::SameLine();
        const auto& preset = kViewportPresets[i];
        const bool is_cur = (vp.visible_width == preset.width && vp.visible_height == preset.height);
        ImGui::PushID(static_cast<int>(i));
        if (is_cur) {
            ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
            ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
        }
        if (ImGui::Button(preset.label)) {
            vp.visible_width = preset.width;
            vp.visible_height = preset.height;
        }
        if (is_cur) ImGui::PopStyleColor(2);
        ImGui::PopID();
    }

    ImGui::Spacing();
    renderViewportSteppers(vp, "pop", false);
    ImGui::Spacing();
    renderEnumCombo("Aspect Mode", 160.0f, kAspectModes, vp.aspect_mode, "Classic");
    renderEnumCombo("Floor View", 160.0f, kFloorViewModes, state_.floor_fade.mode, "Fade");
    ImGui::SetNextItemWidth(160.0f);
    if (ImGui::SliderInt("Floor Fade (ms)", &state_.floor_fade.fade_duration_ms, 0, 1000)) {
        state_.floor_fade.fade_duration_ms = std::clamp(state_.floor_fade.fade_duration_ms, 0, 1000);
    }
    ImGui::SetNextItemWidth(160.0f);
    if (ImGui::SliderInt("Underground Shade (%)", &state_.floor_fade.shadow_floor_intensity, 0, 100, "%d%%")) {
        state_.floor_fade.shadow_floor_intensity = std::clamp(state_.floor_fade.shadow_floor_intensity, 0, 100);
    }
    ImGui::EndPopup();
}

void IngameBoxWindow::renderPlayerSettingsPopup() {
    if (!ImGui::BeginPopup("##player_settings_popup")) return;
    ImGui::TextUnformatted("Player Settings");
    ImGui::Separator();

    auto& player = state_.player;
    ImGui::SetNextItemWidth(180.0f);
    if (ImGui::InputText("Nickname", nickname_buf_, sizeof(nickname_buf_))) {
        player.nickname = nickname_buf_; saveProfileToAppSettings(false);
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) saveProfileToAppSettings(true);

    const char* cur_speed_label = "Custom";
    for (const auto& preset : kSpeedPresets) {
        if (player.speed == preset.speed) { cur_speed_label = preset.label; break; }
    }
    ImGui::SetNextItemWidth(180.0f);
    if (ImGui::BeginCombo("Speed Preset", cur_speed_label)) {
        for (size_t i = 0; i < kSpeedPresets.size(); ++i) {
            const bool selected = (player.speed == kSpeedPresets[i].speed);
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(kSpeedPresets[i].label, selected)) { player.speed = kSpeedPresets[i].speed; saveProfileToAppSettings(true); }
            if (selected) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    int speed_val = player.speed;
    ImGui::SetNextItemWidth(180.0f);
    if (ImGui::InputInt("Speed (10-1500)", &speed_val, 10, 50)) {
        player.speed = std::clamp(speed_val, 10, 1500); saveProfileToAppSettings(false);
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) saveProfileToAppSettings(true);
    ImGui::Spacing();
    ImGui::Checkbox("Show Nameplate", &player.show_nameplate);
    ImGui::Checkbox("Show HP/Mana Bars", &player.show_bars);
    ImGui::Checkbox("Smooth Elevation", &player.smooth_elevation);
    ImGui::EndPopup();
}

} // namespace MapEditor::UI
