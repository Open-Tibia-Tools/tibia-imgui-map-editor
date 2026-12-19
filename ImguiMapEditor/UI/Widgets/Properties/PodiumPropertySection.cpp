#include "PodiumPropertySection.h"
#include "Domain/Item.h"
#include "PropertyWidgets.h"
#include <algorithm>
#include <imgui.h>
#include <variant>

namespace MapEditor::UI::Properties {
namespace {

int readPodiumInt(const Domain::Item& item, const char* key, int fallback) {
    const auto* attr = item.getGenericAttribute(key);
    if (!attr) {
        return fallback;
    }
    if (const auto* v = std::get_if<int64_t>(attr)) {
        return static_cast<int>(*v);
    }
    return fallback;
}

int clampColor(int value) {
    return std::clamp(value, 0, 132);
}

} // namespace

void loadPodiumState(const Domain::Item& item, int& direction, bool& show_outfit,
                     bool& show_mount, bool& show_platform, OutfitEdit& outfit) {
    direction = 0;
    show_outfit = true;
    show_mount = true;
    show_platform = true;
    outfit = OutfitEdit{};

    if (!item.hasPodiumOutfit()) {
        return;
    }

    const int flags = readPodiumInt(item, "podium_flags",
                                    static_cast<int>(kPodiumShowPlatform |
                                                     kPodiumShowOutfit |
                                                     kPodiumShowMount));
    show_platform = (flags & static_cast<int>(kPodiumShowPlatform)) != 0;
    show_outfit = (flags & static_cast<int>(kPodiumShowOutfit)) != 0;
    show_mount = (flags & static_cast<int>(kPodiumShowMount)) != 0;

    direction = std::clamp(readPodiumInt(item, "podium_direction", 0), 0, 3);
    outfit.look_type = std::clamp(readPodiumInt(item, "podium_lookType", 0), 0, 65535);
    outfit.look_head = clampColor(readPodiumInt(item, "podium_lookHead", 0));
    outfit.look_body = clampColor(readPodiumInt(item, "podium_lookBody", 0));
    outfit.look_legs = clampColor(readPodiumInt(item, "podium_lookLegs", 0));
    outfit.look_feet = clampColor(readPodiumInt(item, "podium_lookFeet", 0));
    outfit.look_addon = std::clamp(readPodiumInt(item, "podium_lookAddon", 0), 0, 3);
    outfit.look_mount = std::clamp(readPodiumInt(item, "podium_lookMount", 0), 0, 65535);
    outfit.mount_head = clampColor(readPodiumInt(item, "podium_lookMountHead", 0));
    outfit.mount_body = clampColor(readPodiumInt(item, "podium_lookMountBody", 0));
    outfit.mount_legs = clampColor(readPodiumInt(item, "podium_lookMountLegs", 0));
    outfit.mount_feet = clampColor(readPodiumInt(item, "podium_lookMountFeet", 0));
}

void applyPodiumState(Domain::Item& item, int direction, bool show_outfit,
                      bool show_mount, bool show_platform,
                      const OutfitEdit& outfit) {
    int64_t flags = 0;
    if (show_platform) {
        flags |= kPodiumShowPlatform;
    }
    if (show_outfit) {
        flags |= kPodiumShowOutfit;
    }
    if (show_mount) {
        flags |= kPodiumShowMount;
    }

    item.setGenericAttribute("podium_flags", flags);
    item.setGenericAttribute("podium_direction", static_cast<int64_t>(std::clamp(direction, 0, 3)));
    item.setGenericAttribute("podium_lookType", static_cast<int64_t>(std::clamp(outfit.look_type, 0, 65535)));
    item.setGenericAttribute("podium_lookHead", static_cast<int64_t>(clampColor(outfit.look_head)));
    item.setGenericAttribute("podium_lookBody", static_cast<int64_t>(clampColor(outfit.look_body)));
    item.setGenericAttribute("podium_lookLegs", static_cast<int64_t>(clampColor(outfit.look_legs)));
    item.setGenericAttribute("podium_lookFeet", static_cast<int64_t>(clampColor(outfit.look_feet)));
    item.setGenericAttribute("podium_lookAddon", static_cast<int64_t>(std::clamp(outfit.look_addon, 0, 3)));
    item.setGenericAttribute("podium_lookMount", static_cast<int64_t>(std::clamp(outfit.look_mount, 0, 65535)));
    item.setGenericAttribute("podium_lookMountHead", static_cast<int64_t>(clampColor(outfit.mount_head)));
    item.setGenericAttribute("podium_lookMountBody", static_cast<int64_t>(clampColor(outfit.mount_body)));
    item.setGenericAttribute("podium_lookMountLegs", static_cast<int64_t>(clampColor(outfit.mount_legs)));
    item.setGenericAttribute("podium_lookMountFeet", static_cast<int64_t>(clampColor(outfit.mount_feet)));
}

bool renderPodiumControls(int& direction, bool& show_outfit, bool& show_mount,
                          bool& show_platform, OutfitEdit& outfit,
                          bool warn_otbm5_omitted) {
    bool changed = false;

    if (warn_otbm5_omitted) {
        ImGui::TextDisabled("Note: Podium outfit is omitted when saving as OTBM v5.");
        ImGui::Spacing();
    }

    changed |= PropertyWidgets::inputDirection(direction);
    changed |= ImGui::Checkbox("Show Outfit", &show_outfit);
    ImGui::SameLine();
    changed |= ImGui::Checkbox("Show Mount", &show_mount);
    changed |= ImGui::Checkbox("Show Platform", &show_platform);

    if (show_outfit || show_mount) {
        ImGui::Separator();
        changed |= PropertyWidgets::inputOutfit(outfit);
    }

    return changed;
}

} // namespace MapEditor::UI::Properties
