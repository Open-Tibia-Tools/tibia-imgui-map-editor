#pragma once

#include "UI/Windows/Palettes/IHardcodedPalette.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Domain::Palette {
class Palette;
class PaletteRegistry;
} // namespace MapEditor::Domain::Palette

namespace MapEditor::UI {

class TilesetGridWidget;

struct PaletteWindowRenderView {
  std::string_view activeDynamicName;
  std::string_view activeHardcodedId;
  const Domain::Palette::PaletteRegistry *paletteRegistry = nullptr;
  std::span<const std::string> tilesetNames{};
  int selectedTilesetIndex = 0;
  std::span<const std::unique_ptr<IHardcodedPalette>> hardcodedPalettes{};
  IHardcodedPalette *activeHardcoded = nullptr;
  const HardcodedPaletteContext *hardcodedCtx = nullptr;
  TilesetGridWidget *gridWidget = nullptr;
};

struct PaletteWindowRenderAction {
  std::optional<std::string> selectDynamicPalette{};
  std::optional<std::string> selectHardcodedId{};
  std::optional<size_t> selectTilesetIndex{};
};

/**
 * Renders PaletteWindow chrome, responsive horizontal/vertical body layouts,
 * palette switcher combo, tileset selector controls, and hardcoded modals.
 * Caches formatted tileset display labels whenever the tileset list changes.
 */
class PaletteWindowRenderer {
public:
  void rebuildTilesetLabels(std::span<const std::string> tilesetNames,
                            const Domain::Palette::Palette *palette);
  void clearTilesetLabels() noexcept;

  [[nodiscard]] std::string
  formatWindowTitle(uint32_t instanceId, std::string_view activeDynamicName,
                    std::string_view activeHardcodedId,
                    const IHardcodedPalette *activeHardcoded) const;

  [[nodiscard]] PaletteWindowRenderAction
  renderBody(const PaletteWindowRenderView &view) const;

  void renderHardcodedModals(
      uint32_t instanceId,
      std::span<const std::unique_ptr<IHardcodedPalette>> hardcodedPalettes,
      const HardcodedPaletteContext &ctx) const;

private:
  void renderPaletteSwitcher(const PaletteWindowRenderView &view,
                             PaletteWindowRenderAction &action) const;
  void renderDynamicBody(const PaletteWindowRenderView &view,
                         bool useHorizontalLayout, float controlsPanelWidth,
                         PaletteWindowRenderAction &action) const;
  void renderDynamicHorizontal(const PaletteWindowRenderView &view,
                               float controlsPanelWidth,
                               bool disableLocalSelector,
                               PaletteWindowRenderAction &action) const;
  void renderDynamicVertical(const PaletteWindowRenderView &view,
                             bool disableLocalSelector,
                             PaletteWindowRenderAction &action) const;
  void renderHardcodedBody(const PaletteWindowRenderView &view,
                           IHardcodedPalette &hp, bool useHorizontalLayout,
                           float controlsPanelWidth,
                           PaletteWindowRenderAction &action) const;
  [[nodiscard]] const std::string &tilesetDisplayLabel(size_t index) const;

  std::vector<std::string> tilesetDisplayLabels_;
};

} // namespace MapEditor::UI
