#pragma once

#include "UI/Windows/Palettes/IHardcodedPalette.h"

#include <memory>
#include <string_view>
#include <vector>

namespace MapEditor::UI {

inline constexpr std::string_view kHardcodedPalettePrefix = "hardcoded:";

struct HardcodedPaletteDescriptor {
  std::string_view id;
  std::string_view displayName;
  const char *icon = "";
  const char *shortcutHint = "";
};

[[nodiscard]] std::vector<std::unique_ptr<IHardcodedPalette>>
createHardcodedPalettes();

[[nodiscard]] std::vector<HardcodedPaletteDescriptor>
getHardcodedPaletteDescriptors();

[[nodiscard]] bool isHardcodedPaletteAvailableForMap(
    std::string_view hardcodedId, const Domain::ChunkedMap *map) noexcept;

} // namespace MapEditor::UI
