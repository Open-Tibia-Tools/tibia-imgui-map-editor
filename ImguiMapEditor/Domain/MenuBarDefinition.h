#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace MapEditor::Domain {

enum class MenuItemKind : uint8_t {
    Action,
    Separator,
    Submenu,
    Special,
};

struct MenuEntry {
    MenuItemKind kind = MenuItemKind::Action;
    std::string name;
    std::string action;
    std::string submenu_id;
    std::string special;
    std::string hotkey;
    std::string icon;
    std::string help;
    bool requires_session = false;
    std::vector<MenuEntry> children;
};

struct TopLevelMenu {
    std::string name;
    std::string special;
    std::vector<MenuEntry> items;
};

struct MenuBarDefinition {
    std::string version;
    std::vector<TopLevelMenu> menus;

    [[nodiscard]] bool empty() const noexcept { return menus.empty(); }
};

} // namespace MapEditor::Domain
