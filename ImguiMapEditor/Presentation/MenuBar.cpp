#include "Presentation/MenuBar.h"

#include <format>
#include <ranges>
#include <string>
#include <string_view>

#include <imgui.h>
#include <spdlog/spdlog.h>

#include "Application/MapTabManager.h"
#include "Domain/HotkeyActionIds.h"
#include "Domain/Palette/Palette.h"
#include "IO/MenuBarTomlReader.h"
#include "Presentation/MenuBarIcons.h"
#include "Services/AppSettings.h"
#include "Services/HotkeyRegistry.h"
#include "Services/RecentLocationsService.h"
#include "Services/StoragePaths.h"
#include "UI/Core/Theme.h"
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

} // namespace

MenuBar::MenuBar(Services::ViewSettings& view_settings,
                 Domain::SelectionSettings& selection_settings,
                 UI::MapPanel* map_panel,
                 AppLogic::MapTabManager* tab_manager)
    : view_settings_(view_settings),
      selection_settings_(selection_settings),
      map_panel_(map_panel),
      tab_manager_(tab_manager) {
    registerActions();
}

bool MenuBar::loadBundledMenuBar() {
    const auto path = Services::StoragePaths::findBundledMenuBarToml();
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
        out.implemented = actions_.contains(entry.action);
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
    return tab_manager_ && tab_manager_->getActiveSession() != nullptr;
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

void MenuBar::setMenuTooltip(const char* text) {
    if (text && *text && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", text);
    }
}

void MenuBar::renderReduxStub(const char* label, const char* shortcut,
                              const char* help) {
    ImGui::MenuItem(label, shortcut, false, false);
    if (help && *help && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s\n(Redux - not implemented yet)", help);
    }
}

void MenuBar::render() {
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

            case Domain::MenuItemKind::Submenu:
                if (ImGui::BeginMenu(entry.label.c_str(),
                                     !entry.requires_session || has_session)) {
                    renderEntries(entry.children, has_session);
                    ImGui::EndMenu();
                }
                break;

            case Domain::MenuItemKind::Special:
                if (entry.special == "RECENT_FILES") {
                    renderRecentFilesSubmenu(entry.label.c_str());
                } else if (entry.special == "PALETTE") {
                    renderPaletteSubmenu(entry.label.c_str());
                }
                break;

            case Domain::MenuItemKind::Action:
                if (!entry.implemented) {
                    const char* sc = entry.hotkey.empty() ? nullptr : entry.hotkey.c_str();
                    ImGui::MenuItem(entry.label.c_str(), sc, false, false);
                    setMenuTooltip(entry.tooltip.c_str());
                } else {
                    const auto it = actions_.find(entry.action);
                    if (it == actions_.end()) {
                        break;
                    }
                    const auto& binding = it->second;
                    const bool enabled = binding.is_enabled ? binding.is_enabled() : true;
                    const bool checked = binding.is_checked ? binding.is_checked() : false;
                    std::string shortcut;
                    if (binding.hotkey_action_id) {
                        shortcut = formatActionShortcut(
                            binding.hotkey_action_id,
                            entry.hotkey.empty() ? nullptr : entry.hotkey.c_str());
                    }
                    const char* sc = shortcut.empty() ? nullptr : shortcut.c_str();
                    if (ImGui::MenuItem(entry.label.c_str(), sc, checked, enabled) &&
                        binding.execute) {
                        binding.execute();
                    }
                    setMenuTooltip(entry.tooltip.c_str());
                }
                break;
        }
        ImGui::PopID();
    }
}

void MenuBar::renderFallbackMenu() {
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem(ICON_FA_FOLDER_OPEN " Open...") && on_open_map_) {
            on_open_map_();
        }
        if (ImGui::MenuItem(ICON_FA_GEAR " Preferences...") && on_preferences_) {
            on_preferences_();
        }
        if (ImGui::MenuItem(ICON_FA_SERVER " Client Configuration...") && on_client_config_) {
            on_client_config_();
        }
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_FA_POWER_OFF " Exit") && on_quit_) {
            on_quit_();
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        const std::string sc =
            formatActionShortcut(Domain::Actions::REPLACE_ITEMS, "Ctrl+Shift+F");
        if (ImGui::MenuItem(ICON_FA_ARROWS_ROTATE " Replace Items...",
                            sc.empty() ? nullptr : sc.c_str(), false,
                            hasActiveSession()) &&
            on_replace_items_) {
            on_replace_items_();
        }
        setMenuTooltip("Open Advanced Replace Tool (works without selection).");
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
            const std::string filename = Utils::fromUtf8Path(entry.path.filename());
            const std::string full_path = Utils::fromUtf8Path(entry.path);

            ImGui::PushID(i++);
            if (ImGui::MenuItem(filename.c_str()) && on_open_recent_) {
                on_open_recent_(entry.path, entry.client_index);
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", full_path.c_str());
            }
            ImGui::PopID();
        }

        if (!recent_maps.empty()) {
            ImGui::Separator();
            if (ImGui::MenuItem(ICON_FA_TRASH " Clear Recent Files (imgui)")) {
                recent_service_->clearRecentMaps();
            }
            setMenuTooltip("Clear all entries from the recent files list.");
        }

        ImGui::EndMenu();
    }
}

void MenuBar::renderPaletteSubmenu(const char* label) {
    if (ImGui::BeginMenu(label)) {
        const bool any_visible =
            palette_window_manager_ && palette_window_manager_->arePalettesVisible();
        if (ImGui::MenuItem(ICON_FA_PALETTE " Show Palettes", nullptr, any_visible,
                            palette_window_manager_ != nullptr)) {
            palette_window_manager_->toggleShowPalettes();
        }
        setMenuTooltip("Show or hide all palette windows.");

        if (palette_registry_ && palette_window_manager_) {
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
            const struct {
                const char* id;
                const char* full_id;
                const char* item_label;
                const char* hotkey_action;
                const char* fallback_hotkey;
                const char* help;
            } kHardcodedItems[] = {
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
            };

            for (const auto& item : kHardcodedItems) {
                const bool available = palette_window_manager_->isHardcodedPaletteAvailable(item.id);
                const bool visible = palette_window_manager_->isPaletteWindowVisible(item.full_id);
                const std::string sc_str = item.hotkey_action
                                               ? formatActionShortcut(item.hotkey_action, item.fallback_hotkey)
                                               : std::string{};
                if (ImGui::MenuItem(item.item_label, sc_str.empty() ? nullptr : sc_str.c_str(),
                                    visible, available)) {
                    palette_window_manager_->showOrFocusPalette(item.full_id);
                }
                if (!available && std::string_view(item.id) == "zone") {
                    setMenuTooltip("Requires a map with a zone system (Canary or TFS).");
                } else {
                    setMenuTooltip(item.help);
                }
            }
        }

        ImGui::EndMenu();
    }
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
