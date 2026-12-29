#pragma once

namespace MapEditor {

namespace Domain {
struct GamePreviewState;
struct PlayerLightConfig;
} // namespace Domain

namespace Services {
struct ViewSettings;
} // namespace Services

namespace UI {

// Shared Tibia 6x6x6 light color picker widgets (used by MainWindow and
// IngameBoxToolbarView).
bool renderLightColorPaletteGrid(const char* id, int& color_index);
bool renderLightColorSwatchButton(const char* button_id, const char* popup_id,
                                  int& color_index, float size);

struct IngameBoxToolbarContext {
    Domain::GamePreviewState& state;
    Services::ViewSettings& settings;
    bool can_open_outfit = false;
};

struct IngameBoxToolbarActions {
    bool sync_camera_enabled = false;
    bool open_outfit_requested = false;
    bool lighting_changed = false;
};

/**
 * Toolbar and lighting popup collaborator for IngameBoxWindow.
 * Renders the compact action strip, viewport size steppers, and the
 * Player Light / Preview Lighting popups.
 */
class IngameBoxToolbarView {
public:
    [[nodiscard]] IngameBoxToolbarActions
    render(const IngameBoxToolbarContext& ctx) const;

private:
    static void renderPlayerLightPopup(Domain::PlayerLightConfig& cfg);
    static bool renderPreviewLightPopup(Services::ViewSettings& settings);
};

} // namespace UI
} // namespace MapEditor
