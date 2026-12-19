#pragma once

namespace MapEditor::Domain {
class Item;
}

namespace MapEditor::UI::Properties {

struct OutfitEdit;

inline constexpr int64_t kPodiumShowPlatform = 1 << 0;
inline constexpr int64_t kPodiumShowOutfit = 1 << 1;
inline constexpr int64_t kPodiumShowMount = 1 << 2;

void loadPodiumState(const Domain::Item& item, int& direction, bool& show_outfit,
                     bool& show_mount, bool& show_platform, OutfitEdit& outfit);

void applyPodiumState(Domain::Item& item, int direction, bool show_outfit,
                      bool show_mount, bool show_platform,
                      const OutfitEdit& outfit);

bool renderPodiumControls(int& direction, bool& show_outfit, bool& show_mount,
                          bool& show_platform, OutfitEdit& outfit,
                          bool warn_otbm5_omitted);

} // namespace MapEditor::UI::Properties
