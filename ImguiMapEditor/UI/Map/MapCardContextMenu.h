#pragma once

#include "UI/Map/IMapOverlayHost.h"
#include "UI/Map/MapContextAction.h"
#include <cstdint>
#include <optional>

namespace MapEditor {
namespace Brushes {
class BrushController;
} // namespace Brushes
namespace Core {
class IMapDocumentView;
} // namespace Core
} // namespace MapEditor

namespace MapEditor::UI {

/**
 * Pure ImGui right-click context menu for modular map cards.
 * Stores a value-only MapCardHitInfo snapshot (zero raw Item* or Tile* pointers
 * across frames) and resolves live targets ABA-safely by instance_id during
 * render(). Emits typed UI::MapContextAction values.
 */
class MapCardContextMenu {
public:
  static constexpr const char *kPopupId = "MapCardContextMenu";

  struct RenderContext {
    const Core::IMapDocumentView *document = nullptr;
    const Brushes::BrushController *brush_controller = nullptr;
    bool allow_search = true;
  };

  MapCardContextMenu() = default;

  void show(const MapCardHitInfo &hit);
  void close() noexcept;

  [[nodiscard]] MapContextAction render(const RenderContext &ctx);

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }
  [[nodiscard]] std::optional<uint64_t> getPinnedCardToken() const noexcept {
    return (is_open_ && hit_.card_token != 0u)
               ? std::optional<uint64_t>{hit_.card_token}
               : std::nullopt;
  }

private:
  void renderHeader() const;
  void renderPrimaryCardActions(const RenderContext &ctx,
                                MapContextAction &out_action) const;
  void renderMacroCardActions(const RenderContext &ctx,
                              MapContextAction &out_action) const;

  MapCardHitInfo hit_{};
  bool is_open_ = false;
  bool open_pending_ = false;
};

} // namespace MapEditor::UI
