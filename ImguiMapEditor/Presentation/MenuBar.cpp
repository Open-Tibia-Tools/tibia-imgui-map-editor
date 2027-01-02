#include "Presentation/MenuBar.h"

#include <array>
#include <format>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <imgui.h>
#include <spdlog/spdlog.h>

#include "Core/Feedback/FeedbackHelpers.h"
#include "Core/Tooltips/MapCardFilterSlot.h"
#include "Domain/HotkeyActionIds.h"
#include "Domain/Palette/Palette.h"
#include "IO/MenuBarTomlReader.h"
#include "Presentation/MenuBarIcons.h"
#include "Services/AppSettings.h"
#include "Services/HotkeyRegistry.h"
#include "Services/RecentLocationsService.h"
#include "Services/StoragePaths.h"
#include "UI/Core/Theme.h"
#include "UI/Map/MapPanel.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Windows/PaletteWindowManager.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

namespace MapEditor {
namespace Presentation {
namespace {

constexpr std::string_view kReduxSuffix = " (redux)";
constexpr std::string_view kReduxNote = "(Redux - not implemented yet)";

[[nodiscard]] bool hasReduxSuffix(std::string_view text) noexcept {
    return text.ends_with(kReduxSuffix);
}

struct HardcodedPaletteMenuItem {
    const char* id;
    const char* full_id;
    const char* item_label;
    const char* hotkey_action;
    const char* fallback_hotkey;
    const char* help;
};

constexpr std::array<HardcodedPaletteMenuItem, 6> kHardcodedPaletteItems{{
    {"all_items", "hardcoded:all_items", ICON_FA_BOXES_STACKED " All items",
     nullptr, nullptr, "Select the All items palette."},
    {"all_brushes", "hardcoded:all_brushes", ICON_FA_SWATCHBOOK " All brushes",
     nullptr, nullptr, "Select the All brushes palette."},
    {"house", "hardcoded:house", ICON_FA_HOUSE " House",
     Domain::Actions::PALETTE_HOUSE, "H", "Select the House palette."},
    {"waypoint", "hardcoded:waypoint", ICON_FA_FLAG " Waypoint",
     Domain::Actions::PALETTE_WAYPOINT, "W", "Select the Waypoint palette."},
    {"zone", "hardcoded:zone", ICON_FA_VECTOR_SQUARE " Zone",
     nullptr, nullptr, "Select the Zone palette."},
    {"town", "hardcoded:town", ICON_FA_CITY " Town",
     Domain::Actions::PALETTE_TOWN, "T", "Select the Town palette."},
}};

} // namespace

MenuBar::MenuBar(Services::ViewSettings& view_settings,
                 Domain::SelectionSettings& selection_settings,
                 UI::MapPanel* map_panel,
                 Core::ISessionTabProvider* tab_manager)
    : view_settings_(view_settings),
      selection_settings_(selection_settings),
      map_panel_(map_panel),
      action_registrar_(MenuBarActionRegistrar::Context{
          .view_settings = view_settings_,
          .selection_settings = selection_settings_,
          .callbacks = callbacks_,
          .map_panel = map_panel_,
          .tab_manager = tab_manager,
      }) {
}

bool MenuBar::loadBundledMenuBar(const Services::StoragePaths& storage_paths) {
    const auto path = storage_paths.findBundledMenuBarToml();
    if (path.empty()) {
        spdlog::error("[MenuBar] Bundled data/menubar.toml not found; using fallback menu.");
        return false;
    }

    auto result = IO::MenuBarTomlReader::loadFromFile(path);
    for (const auto& warning : result.warnings) {
        spdlog::warn("[MenuBar] {}", warning);
    }
    if (!result.success) {
        spdlog::error("[MenuBar] Failed to load '{}': {}; using fallback menu.",
                      Utils::fromUtf8Path(path), result.error);
        return false;
    }

    spdlog::info("[MenuBar] Loaded {} top-level menus from '{}'.",
                 result.definition.menus.size(), Utils::fromUtf8Path(path));
    setDefinition(std::move(result.definition));
    return true;
}

void MenuBar::setDefinition(Domain::MenuBarDefinition definition) {
    definition_ = std::move(definition);
    rebuildDisplayCache();
}

void MenuBar::rebuildDisplayCache() {
    rendered_menus_.clear();
    rendered_menus_.reserve(definition_.menus.size());

    for (const auto& menu : definition_.menus) {
        RenderedTopMenu out;
        out.name = menu.name;
        out.special = menu.special;
        out.items.reserve(menu.items.size());
        for (const auto& entry : menu.items) {
            out.items.push_back(buildRenderedEntry(entry));
        }
        rendered_menus_.push_back(std::move(out));
    }
}

MenuBar::RenderedEntry MenuBar::buildRenderedEntry(const Domain::MenuEntry& entry) const {
    RenderedEntry out;
    out.kind = entry.kind;
    out.action = entry.action;
    out.special = entry.special;
    out.hotkey = entry.hotkey;
    out.requires_session = entry.requires_session;

    const std::string_view glyph = resolveMenuBarIcon(entry.icon);
    std::string prefix;
    if (!glyph.empty()) {
        prefix.reserve(glyph.size() + 1);
        prefix.append(glyph);
        prefix.push_back(' ');
    }

    if (entry.kind == Domain::MenuItemKind::Action) {
        out.implemented = action_registrar_.hasAction(entry.action);
        out.label = prefix + entry.name;
        if (!out.implemented) {
            if (!hasReduxSuffix(out.label)) {
                out.label.append(kReduxSuffix);
            }
            if (entry.help.empty()) {
                out.tooltip = kReduxNote;
            } else {
                out.tooltip = entry.help;
                out.tooltip.push_back('\n');
                out.tooltip.append(kReduxNote);
            }
        } else {
            out.tooltip = entry.help;
        }
    } else if (entry.kind == Domain::MenuItemKind::Submenu ||
               entry.kind == Domain::MenuItemKind::Special) {
        out.label = prefix + entry.name;
        out.tooltip = entry.help;
        out.children.reserve(entry.children.size());
        for (const auto& child : entry.children) {
            out.children.push_back(buildRenderedEntry(child));
        }
    }

    return out;
}

bool MenuBar::hasActiveSession() const noexcept {
    return action_registrar_.hasActiveSession();
}

std::string MenuBar::formatActionShortcut(const char* action_id,
                                          const char* fallback) const {
    if (hotkey_registry_ && action_id) {
        if (const auto* binding = hotkey_registry_->findByAction(action_id)) {
            return Services::HotkeyRegistry::formatShortcut(*binding);
        }
    }
    return fallback ? fallback : "";
}

void MenuBar::render(bool registries_busy) {
    registries_busy_ = registries_busy;
    if (rendered_menus_.empty()) {
        renderFallbackMenu();
        return;
    }

    const bool has_session = hasActiveSession();
    int menu_idx = 0;
    for (const auto& menu : rendered_menus_) {
        ImGui::PushID(menu_idx++);
        if (menu.special == "THEME") {
            renderThemeMenu(menu.name.c_str());
        } else if (ImGui::BeginMenu(menu.name.c_str())) {
            renderEntries(menu.items, has_session);
            ImGui::EndMenu();
        }
        ImGui::PopID();
    }

    const std::string y_sc = formatActionShortcut(
        Domain::Actions::SHOW_TOOLTIPS, hotkey_registry_ ? "" : "Y");
    const bool chord_sc_ok = !y_sc.empty() && y_sc.find('+') == std::string::npos;
    const std::string toggle_lbl =
        y_sc.empty()
            ? std::string(ICON_FA_COMMENT_DOTS "###MenuBarMapCardsToggle")
            : std::format(ICON_FA_COMMENT_DOTS " {}###MenuBarMapCardsToggle", y_sc);
    const std::string toggle_tip =
        chord_sc_ok
            ? std::format("Show Map Cards ({}) - Right-click to filter categories ({}+1..{}+99)",
                          y_sc, y_sc, y_sc)
            : (y_sc.empty()
                   ? std::string("Show Map Cards - Right-click to filter categories")
                   : std::format("Show Map Cards ({}) - Right-click to filter categories",
                                 y_sc));

    int pushed_colors = 0;
    if (view_settings_.show_tooltips) {
        ImGui::PushStyleColor(ImGuiCol_Button,
                              ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        pushed_colors = 1;
    } else {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::MutedText());
        pushed_colors = 2;
    }
    if (ImGui::SmallButton(toggle_lbl.c_str())) {
        view_settings_.show_tooltips = !view_settings_.show_tooltips;
    }
    ImGui::PopStyleColor(pushed_colors);
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        ImGui::OpenPopup("##MenuBarMapCardsPopup");
    }
    UI::Utils::SetActionTooltip(true, toggle_tip);
    if (ImGui::BeginPopup("##MenuBarMapCardsPopup")) {
        renderMapCardsMenuItems();
        ImGui::EndPopup();
    }
}

void MenuBar::renderEntries(const std::vector<RenderedEntry>& entries,
                            bool has_session) {
    int idx = 0;
    for (const auto& entry : entries) {
        ImGui::PushID(idx++);
        switch (entry.kind) {
            case Domain::MenuItemKind::Separator:
                ImGui::Separator();
                break;

            case Domain::MenuItemKind::Submenu: {
                const bool submenu_enabled = !entry.requires_session || has_session;
                if (ImGui::BeginMenu(entry.label.c_str(), submenu_enabled)) {
                    renderEntries(entry.children, has_session);
                    ImGui::EndMenu();
                } else if (!submenu_enabled) {
                    UI::Utils::SetActionTooltip(false, {}, "Open or create a map first.");
                }
                break;
            }

            case Domain::MenuItemKind::Special:
                if (entry.special == "RECENT_FILES") {
                    renderRecentFilesSubmenu(entry.label.c_str());
                } else if (entry.special == "PALETTE") {
                    renderPaletteSubmenu(entry.label.c_str());
                } else if (entry.special == "MAP_CARDS") {
                    renderMapCardsSubmenu(entry.label.c_str());
                }
                break;

            case Domain::MenuItemKind::Action:
                if (!entry.implemented) {
                    const char* sc = entry.hotkey.empty() ? nullptr : entry.hotkey.c_str();
                    ImGui::MenuItem(entry.label.c_str(), sc, false, false);
                    UI::Utils::SetActionTooltip(false, {}, entry.tooltip);
                } else {
                    const auto* binding = action_registrar_.findAction(entry.action);
                    if (!binding) {
                        break;
                    }
                    const bool enabled = binding->is_enabled ? binding->is_enabled() : true;
                    const bool checked = binding->is_checked ? binding->is_checked() : false;
                    std::string shortcut;
                    if (binding->hotkey_action_id) {
                        shortcut = formatActionShortcut(
                            binding->hotkey_action_id,
                            entry.hotkey.empty() ? nullptr : entry.hotkey.c_str());
                    }
                    const char* sc = shortcut.empty() ? nullptr : shortcut.c_str();
                    if (ImGui::MenuItem(entry.label.c_str(), sc, checked, enabled) &&
                        binding->execute) {
                        binding->execute();
                    }
                    std::string_view disabled_tip{};
                    if (!enabled) {
                        if (binding->disabled_reason) {
                            disabled_tip = binding->disabled_reason();
                        }
                        if (disabled_tip.empty()) {
                            disabled_tip = entry.tooltip;
                        }
                    }
                    UI::Utils::SetActionTooltip(enabled, entry.tooltip, disabled_tip);
                }
                break;
        }
        ImGui::PopID();
    }
}

void MenuBar::renderFallbackMenu() {
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem(ICON_FA_FOLDER_OPEN " Open...") && callbacks_.on_open_map) {
            callbacks_.on_open_map();
        }
        if (ImGui::MenuItem(ICON_FA_GEAR " Preferences...") && callbacks_.on_preferences) {
            callbacks_.on_preferences();
        }
        if (ImGui::MenuItem(ICON_FA_SERVER " Client Configuration...") && callbacks_.on_client_config) {
            callbacks_.on_client_config();
        }
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_FA_POWER_OFF " Exit") && callbacks_.on_quit) {
            callbacks_.on_quit();
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        const std::string sc =
            formatActionShortcut(Domain::Actions::REPLACE_ITEMS, "Ctrl+Shift+F");
        const bool has_session = hasActiveSession();
        if (ImGui::MenuItem(ICON_FA_ARROWS_ROTATE " Replace Items...",
                            sc.empty() ? nullptr : sc.c_str(), false,
                            has_session) &&
            callbacks_.on_replace_items) {
            callbacks_.on_replace_items();
        }
        UI::Utils::SetActionTooltip(
            has_session, "Open Advanced Replace Tool (works without selection).",
            "Open or create a map first.");
        ImGui::EndMenu();
    }
}

void MenuBar::renderRecentFilesSubmenu(const char* label) {
    const bool has_recent = recent_service_ && !recent_service_->getRecentMaps().empty();

    if (ImGui::BeginMenu(label, has_recent)) {
        if (!recent_service_) {
            ImGui::EndMenu();
            return;
        }

        const auto& recent_maps = recent_service_->getRecentMaps();
        int i = 0;
        for (const auto& entry : recent_maps | std::views::take(10)) {
            const std::string filename =
                UI::Utils::escapeImGuiLabel(Utils::fromUtf8Path(entry.path.filename()));
            const std::string full_path = Utils::fromUtf8Path(entry.path);

            ImGui::PushID(i++);
            if (ImGui::MenuItem(filename.c_str()) && callbacks_.on_open_recent) {
                callbacks_.on_open_recent(entry.path, entry.client_index);
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", full_path.c_str());
            }
            ImGui::PopID();
        }

        if (!recent_maps.empty()) {
            ImGui::Separator();
            if (ImGui::MenuItem(ICON_FA_TRASH " Clear Recent Files")) {
                recent_service_->clearRecentMaps();
                Core::UserFeedback::postStatusOrLog(
                    feedback_sink_, Core::UserFeedback::Severity::Info,
                    "MenuBar", "Cleared recent files list");
            }
            UI::Utils::SetActionTooltip(
                true, "Clear all entries from the recent files list.");
        }

        ImGui::EndMenu();
    } else if (!has_recent) {
        UI::Utils::SetActionTooltip(false, {}, "No recent files yet.");
    }
}

void MenuBar::renderPaletteSubmenu(const char* label) {
    if (ImGui::BeginMenu(label)) {
        const bool any_visible =
            palette_window_manager_ && palette_window_manager_->arePalettesVisible();
        const bool has_palette_mgr = (palette_window_manager_ != nullptr);
        if (ImGui::MenuItem(ICON_FA_PALETTE " Show Palettes", nullptr, any_visible,
                            has_palette_mgr)) {
            palette_window_manager_->toggleShowPalettes();
        }
        UI::Utils::SetActionTooltip(has_palette_mgr, "Show or hide all palette windows.",
                                    "Palette manager is unavailable.");

        if (!registries_busy_ && palette_registry_ && palette_window_manager_) {
            const auto& palette_names = palette_registry_->getPaletteNames();
            if (!palette_names.empty()) {
                ImGui::Separator();
                int idx = 0;
                for (const auto& name : palette_names) {
                    ImGui::PushID(idx++);
                    const bool visible = palette_window_manager_->isPaletteWindowVisible(name);
                    const std::string item_label = std::string(ICON_FA_PALETTE " ") + name;
                    if (ImGui::MenuItem(item_label.c_str(), nullptr, visible)) {
                        palette_window_manager_->showOrFocusPalette(name);
                    }
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                        const std::string tip = std::format("Open or focus the {} palette.", name);
                        ImGui::SetTooltip("%s", tip.c_str());
                    }
                    ImGui::PopID();
                }
            }
        }

        if (palette_window_manager_) {
            ImGui::Separator();
            for (const auto& item : kHardcodedPaletteItems) {
                const bool available = palette_window_manager_->isHardcodedPaletteAvailable(item.id);
                const bool visible = palette_window_manager_->isPaletteWindowVisible(item.full_id);
                const std::string sc_str = item.hotkey_action
                                               ? formatActionShortcut(item.hotkey_action, item.fallback_hotkey)
                                               : std::string{};
                if (ImGui::MenuItem(item.item_label, sc_str.empty() ? nullptr : sc_str.c_str(),
                                    visible, available)) {
                    palette_window_manager_->showOrFocusPalette(item.full_id);
                }
                UI::Utils::SetActionTooltip(
                    available, item.help ? std::string_view(item.help) : std::string_view{},
                    std::string_view(item.id) == "zone"
                        ? std::string_view("Requires a map with a zone system (Canary or TFS).")
                        : std::string_view("Palette is currently unavailable."));
            }
        }

        ImGui::EndMenu();
    }
}

void MenuBar::renderMapCardsSubmenu(const char* label) {
    if (ImGui::BeginMenu(label)) {
        renderMapCardsMenuItems();
        ImGui::EndMenu();
    }
}

void MenuBar::renderMapCardsMenuItems() {
    ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
    const std::string y_sc = formatActionShortcut(
        Domain::Actions::SHOW_TOOLTIPS, hotkey_registry_ ? "" : "Y");
    const bool chord_sc_ok = !y_sc.empty() && y_sc.find('+') == std::string::npos;
    if (ImGui::MenuItem(ICON_FA_COMMENT_DOTS " Show Map Cards (Master)",
                        y_sc.empty() ? nullptr : y_sc.c_str(),
                        view_settings_.show_tooltips)) {
        view_settings_.show_tooltips = !view_settings_.show_tooltips;
    }
    if (ImGui::MenuItem("Enable All Categories")) {
        view_settings_.map_card_filters.setAll(true);
        view_settings_.show_tooltips = true;
    }
    if (ImGui::MenuItem("Disable All Categories")) {
        view_settings_.map_card_filters.setAll(false);
    }
    ImGui::Separator();
    const auto slots =
        map_panel_
            ? map_panel_->getRegisteredMapCardSlots()
            : std::span<const Core::Tooltips::MapCardSlotDescriptor>(
                  Core::Tooltips::BuiltinMapCardSlots::kBuiltinMapCardSlots);
    for (const auto& desc : slots) {
        ImGui::PushID(static_cast<int>(desc.slot));
        const std::string sc =
            chord_sc_ok ? std::format("{}+{}", y_sc, desc.slot) : std::string{};
        const std::string item_lbl = UI::Utils::escapeImGuiLabel(desc.label);
        const bool enabled = view_settings_.map_card_filters.isSlotEnabled(desc.slot);
        if (ImGui::MenuItem(item_lbl.c_str(), sc.empty() ? nullptr : sc.c_str(),
                            enabled)) {
            const bool next = view_settings_.map_card_filters.toggleSlot(desc.slot);
            if (next && !view_settings_.show_tooltips) {
                view_settings_.show_tooltips = true;
            }
        }
        ImGui::PopID();
    }
    ImGui::PopItemFlag();
}

void MenuBar::renderThemeMenu(const char* label) {
    if (ImGui::BeginMenu(label)) {
        ThemeType* theme_target = app_settings_ ? &app_settings_->theme : current_theme_;
        for (const auto& theme : AVAILABLE_THEMES) {
            ImGui::PushID(static_cast<int>(theme.type));
            const bool is_current = theme_target && (*theme_target == theme.type);
            if (ImGui::MenuItem(theme.name, nullptr, is_current, true)) {
                ApplyTheme(theme.type);
                if (theme_target) {
                    *theme_target = theme.type;
                }
                if (current_theme_ && current_theme_ != theme_target) {
                    *current_theme_ = theme.type;
                }
            }
            if (ImGui::IsItemHovered() && theme.description) {
                ImGui::SetTooltip("%s", theme.description);
            }
            ImGui::PopID();
        }
        ImGui::EndMenu();
    }
}

} // namespace Presentation
} // namespace MapEditor
