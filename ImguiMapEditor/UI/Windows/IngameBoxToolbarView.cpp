#include "UI/Windows/IngameBoxToolbarView.h"

#include "Domain/GamePreviewState.h"
#include "Domain/LightingSettings.h"
#include "Rendering/Light/LightColorPalette.h"
#include "Services/ViewSettings.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <imgui.h>

namespace MapEditor::UI {
namespace {

namespace SC = SemanticColors;

template <typename EnumT>
struct EnumOption {
    EnumT value;
    const char* label;
};

constexpr std::array<EnumOption<Domain::PlayerLightConfig::Preset>, 6>
    kPlayerLightPresets = {{
        {Domain::PlayerLightConfig::Preset::Off, "Off"},
        {Domain::PlayerLightConfig::Preset::UtevoLux, "Utevo Lux (6)"},
        {Domain::PlayerLightConfig::Preset::UtevoGranLux, "Utevo Gran Lux (8)"},
        {Domain::PlayerLightConfig::Preset::UtevoVisLux, "Utevo Vis Lux (9)"},
        {Domain::PlayerLightConfig::Preset::Torch, "Torch (7, Orange)"},
        {Domain::PlayerLightConfig::Preset::Custom, "Custom"}
    }};

template <typename T, size_t N>
const char* findEnumLabel(const std::array<EnumOption<T>, N>& opts, T value,
                          const char* fallback) noexcept {
    for (const auto& opt : opts) {
        if (opt.value == value) {
            return opt.label;
        }
    }
    return fallback;
}

template <typename T, size_t N>
bool renderEnumCombo(const char* id, float width,
                     const std::array<EnumOption<T>, N>& opts, T& value,
                     const char* fallback) {
    bool changed = false;
    if (width > 0.0f) {
        ImGui::SetNextItemWidth(width);
    }
    if (ImGui::BeginCombo(id, findEnumLabel(opts, value, fallback))) {
        for (size_t i = 0; i < N; ++i) {
            const bool selected = (value == opts[i].value);
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(opts[i].label, selected)) {
                value = opts[i].value;
                changed = true;
            }
            if (selected) {
                ImGui::SetItemDefaultFocus();
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return changed;
}

void stepViewport(Domain::ViewportConfig& vp, int dw, int dh) noexcept {
    vp.visible_width += dw;
    vp.visible_height += dh;
    vp = Domain::sanitizeViewportConfig(vp);
}

void renderViewportSteppers(Domain::ViewportConfig& vp, const char* id_prefix) {
    ImGui::PushID(id_prefix);
    auto stepBtn = [&](const char* id, const char* icon, const char* tip,
                       bool disabled, int dw, int dh) {
        if (Utils::RenderSquareIconButton(id, icon, tip, false, disabled,
                                          SC::INFO)) {
            stepViewport(vp, dw, dh);
        }
    };
    const bool w_min = (vp.visible_width <= Domain::ViewportConfig::MIN_WIDTH);
    const bool w_max = (vp.visible_width >= Domain::ViewportConfig::MAX_WIDTH);
    const bool h_min =
        (vp.visible_height <= Domain::ViewportConfig::MIN_HEIGHT);
    const bool h_max =
        (vp.visible_height >= Domain::ViewportConfig::MAX_HEIGHT);

    stepBtn("w-", ICON_FA_MINUS,
            w_min ? "Minimum viewport width (15)" : "Decrease viewport width",
            w_min, -2, 0);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%2d", vp.visible_width);
    ImGui::SameLine();
    stepBtn("w+", ICON_FA_PLUS,
            w_max ? "Maximum viewport width (33)" : "Increase viewport width",
            w_max, +2, 0);
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("x");
    ImGui::SameLine();
    stepBtn("h-", ICON_FA_MINUS,
            h_min ? "Minimum viewport height (11)" : "Decrease viewport height",
            h_min, 0, -2);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%2d", vp.visible_height);
    ImGui::SameLine();
    stepBtn("h+", ICON_FA_PLUS,
            h_max ? "Maximum viewport height (33)" : "Increase viewport height",
            h_max, 0, +2);
    ImGui::PopID();
}

} // namespace

bool renderLightColorPaletteGrid(const char* id, int& color_index) {
    color_index = std::clamp(color_index, 0, 215);
    bool changed = false;

    ImGui::PushID(id);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 2.0f));
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    constexpr int kCols = 18;
    constexpr float kSwatchSz = 14.0f;

    for (int idx = 0; idx < 216; ++idx) {
        if ((idx % kCols) != 0) {
            ImGui::SameLine();
        }
        uint8_t r8 = 0, g8 = 0, b8 = 0;
        Rendering::LightColorPalette::from8bit(static_cast<uint8_t>(idx), r8,
                                               g8, b8);
        ImGui::PushID(idx);
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        if (ImGui::ColorButton(
                "##sw", ImVec4(r8 / 255.0f, g8 / 255.0f, b8 / 255.0f, 1.0f),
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
                              static_cast<unsigned>(r8),
                              static_cast<unsigned>(g8),
                              static_cast<unsigned>(b8));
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
    Rendering::LightColorPalette::from8bitFloat(
        static_cast<uint8_t>(color_index), r, g, b);

    if (ImGui::ColorButton(button_id, ImVec4(r, g, b, 1.0f),
                           ImGuiColorEditFlags_NoTooltip |
                               ImGuiColorEditFlags_NoDragDrop,
                           ImVec2(size, size))) {
        ImGui::OpenPopup(popup_id);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Light Color (%d) - click to pick from 6x6x6 palette",
                          color_index);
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

IngameBoxToolbarActions
IngameBoxToolbarView::render(const IngameBoxToolbarContext& ctx) const {
    IngameBoxToolbarActions actions{};

    if (Utils::RenderSquareIconButton(
            "sync_cam", ICON_FA_LOCATION_CROSSHAIRS,
            ctx.state.sync_with_editor_camera
                ? "Sync with Editor Camera: ON (player follows editor camera)"
                : "Sync with Editor Camera: OFF (click to sync player with editor camera)",
            ctx.state.sync_with_editor_camera, false, SC::SAVED)) {
        ctx.state.sync_with_editor_camera = !ctx.state.sync_with_editor_camera;
        if (ctx.state.sync_with_editor_camera) {
            actions.sync_camera_enabled = true;
        }
    }

    ImGui::SameLine();
    if (Utils::RenderSquareIconButton(
            "outfit", ICON_FA_SHIRT,
            ctx.can_open_outfit
                ? "Player & Outfit Settings..."
                : "Player & Outfit Settings (unavailable: no client data or dialog wired)",
            false, !ctx.can_open_outfit, SC::INFO)) {
        actions.open_outfit_requested = true;
    }

    ImGui::SameLine();
    const bool dark_preview = ctx.settings.preview_lighting_enabled &&
                              ctx.settings.preview_server_light_intensity < 140;
    if (Utils::RenderSquareIconButton(
            "prv_light_toggle",
            dark_preview ? ICON_FA_MOON "##btn" : ICON_FA_SUN "##btn",
            ctx.settings.preview_lighting_enabled
                ? "Preview Lighting: ON (click to disable)"
                : "Preview Lighting: OFF (click to enable)",
            ctx.settings.preview_lighting_enabled, false, SC::INFO)) {
        ctx.settings.preview_lighting_enabled =
            !ctx.settings.preview_lighting_enabled;
        actions.lighting_changed = true;
    }

    ImGui::SameLine();
    Utils::RenderSquareMenuButton(
        "prv_light_sliders", ICON_FA_SLIDERS,
        "Preview Lighting Sliders (Server Light & Client Ambient)",
        "##preview_light_popup", false, false, SC::INFO);

    ImGui::SameLine();
    const bool pl_active =
        (ctx.state.player.light.preset !=
         Domain::PlayerLightConfig::Preset::Off) &&
        (Domain::playerLightForConfig(ctx.state.player.light).intensity > 0);
    Utils::RenderSquareMenuButton(
        "pl_light", ICON_FA_LIGHTBULB,
        "Player Light (Torch / Utevo Lux / Custom)", "##player_light_popup",
        pl_active, false, SC::GOLD);

    ImGui::SameLine();
    if (Utils::RenderSquareIconButton(
            "noclip", ICON_FA_GHOST,
            ctx.state.player.no_clip
                ? "No-Clip: ON (N to toggle | PgUp/PgDn to change floor)"
                : "No-Clip: OFF (N to toggle | PgUp/PgDn to change floor)",
            ctx.state.player.no_clip, false, SC::WARNING)) {
        ctx.state.player.no_clip = !ctx.state.player.no_clip;
    }

    if (ImGui::GetContentRegionAvail().x >= 175.0f) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("|");
        ImGui::SameLine();
    }
    renderViewportSteppers(ctx.state.viewport, "tb");

    renderPlayerLightPopup(ctx.state.player.light);
    if (renderPreviewLightPopup(ctx.settings)) {
        actions.lighting_changed = true;
    }
    return actions;
}

void IngameBoxToolbarView::renderPlayerLightPopup(
    Domain::PlayerLightConfig& cfg) {
    if (!ImGui::BeginPopup("##player_light_popup")) {
        return;
    }
    ImGui::TextUnformatted("Player Light");
    ImGui::Separator();

    const auto prev_preset = cfg.preset;
    if (renderEnumCombo("Preset##pl_preset", 170.0f, kPlayerLightPresets,
                        cfg.preset, "Off") &&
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

bool IngameBoxToolbarView::renderPreviewLightPopup(
    Services::ViewSettings& settings) {
    if (!ImGui::BeginPopup("##preview_light_popup")) {
        return false;
    }
    ImGui::TextUnformatted("Preview Lighting");
    ImGui::Separator();

    if (ImGui::Checkbox("Sync with Map##prv_sync",
                        &settings.preview_light_sync_with_map) &&
        settings.preview_light_sync_with_map) {
        settings.preview_server_light_intensity =
            std::clamp(settings.map_server_light_intensity, 0, 255);
        settings.preview_server_light_color =
            std::clamp(settings.map_server_light_color, 0, 215);
        settings.preview_client_ambient_percent =
            std::clamp(settings.map_client_ambient_percent, 0, 100);
    }
    Utils::SetTooltipOnHover(
        "Keep Preview lighting sliders synchronized with the Main Map");
    ImGui::Separator();

    bool light_values_changed = false;
    ImGui::SetNextItemWidth(160.0f);
    if (ImGui::SliderInt("Intensity##prv_int",
                         &settings.preview_server_light_intensity, 0, 255)) {
        light_values_changed = true;
    }

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Color:");
    ImGui::SameLine();
    if (renderLightColorSwatchButton("##prv_col_sw", "##prv_col_grid_pop",
                                     settings.preview_server_light_color,
                                     ImGui::GetFrameHeight())) {
        light_values_changed = true;
    }
    ImGui::SameLine();
    ImGui::Text("(%d)", settings.preview_server_light_color);

    ImGui::SetNextItemWidth(160.0f);
    if (ImGui::SliderInt("Client Ambient##prv_cli",
                         &settings.preview_client_ambient_percent, 0, 100,
                         "%d%%")) {
        light_values_changed = true;
    }
    Utils::SetTooltipOnHover(
        "Raises minimum ambient brightness without changing server light (underground ignores server light).");

    if (light_values_changed && settings.preview_light_sync_with_map) {
        settings.map_server_light_intensity =
            std::clamp(settings.preview_server_light_intensity, 0, 255);
        settings.map_server_light_color =
            std::clamp(settings.preview_server_light_color, 0, 215);
        settings.map_client_ambient_percent =
            std::clamp(settings.preview_client_ambient_percent, 0, 100);
    }
    ImGui::EndPopup();
    return true;
}

} // namespace MapEditor::UI
