#pragma once

#include "Brushes/BrushPickTypes.h"
#include "Domain/Position.h"
#include "Services/Properties/PropertyTargetResolver.h"
#include "UI/Map/MapContextAction.h"
#include "UI/Map/MapContextBrushMenuSection.h"
#include "UI/Utils/MenuIconWidgets.h"
#include <cstddef>
#include <cstdint>

namespace MapEditor {
namespace Brushes {
class BrushController;
class BrushRegistry;
} // namespace Brushes
namespace Core {
class IMapDocumentView;
class ISessionHistoryView;
} // namespace Core
namespace Domain {
class ChunkedMap;
class Item;
class Tile;
} // namespace Domain
namespace Services {
class ClipboardService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services
} // namespace MapEditor

namespace MapEditor::UI {

using BrushPickMode = Brushes::BrushPickMode;

/**
 * Pure ImGui right-click context menu for map tiles/items.
 * Never mutates ChunkedMap, ClipboardService, or HistoryManager directly;
 * emits a typed UI::MapContextAction dispatched by MapContextActionDispatcher.
 */
class MapContextMenu {
public:
  static constexpr size_t kBrushOptionCount =
      MapContextBrushMenuSection::kBrushOptionCount;

  using BrushCandidate = MapContextBrushMenuSection::BrushCandidate;
  using BrushVisualIconContext =
      MapContextBrushMenuSection::BrushVisualIconContext;
  using BrushCandidateGroup = MapContextBrushMenuSection::BrushCandidateGroup;

  [[nodiscard]] static Utils::MenuVisualIcon resolveBrushCandidateIcon(
      const BrushCandidate &candidate, BrushPickMode mode,
      const char *fallback_glyph, const BrushVisualIconContext &ctx);

  struct RenderContext {
    const Core::IMapDocumentView *document = nullptr;
    const Core::ISessionHistoryView *history = nullptr;
    const Services::ClipboardService *clipboard = nullptr;
    const Brushes::BrushController *brush_controller = nullptr;
    bool pixel_perfect_active = false;
    bool allow_search = true;
    bool allow_replace = true;
  };

  MapContextMenu();

  void show(const Domain::Position &pos);

  [[nodiscard]] MapContextAction render(const RenderContext &ctx);

  void setSpriteManager(Services::SpriteManager *sprite_manager) {
    brush_section_.setSpriteManager(sprite_manager);
  }
  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *technical_items) {
    brush_section_.setTechnicalItemRegistry(technical_items);
  }
  void setBrushRegistry(const Brushes::BrushRegistry *brush_registry) {
    brush_section_.setBrushRegistry(brush_registry);
  }

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }

private:
  void renderClipboardActions(const RenderContext &ctx,
                              MapContextAction &out_action);
  void renderItemActions(
      const RenderContext &ctx,
      const Services::Properties::ContextMenuTargetInfo &target_info,
      MapContextAction &out_action);
  void renderTileActions(
      const Services::Properties::ContextMenuTargetInfo &target_info,
      MapContextAction &out_action);
  void invalidateBulkSpawnCache() noexcept;
  void refreshBulkSpawnCache(const Core::IMapDocumentView *document,
                             const Core::ISessionHistoryView *history) noexcept;

  bool is_open_ = false;
  Domain::Position position_{};
  const Domain::Tile *current_tile_ = nullptr;
  const Domain::Item *selected_item_ = nullptr;
  bool has_single_selection_context_ = false;

  bool bulk_spawn_cache_valid_ = false;
  const Domain::ChunkedMap *bulk_spawn_cache_map_ = nullptr;
  uint64_t bulk_spawn_cache_sel_rev_ = 0;
  uint64_t bulk_spawn_cache_map_epoch_ = 0;
  uint32_t bulk_spawn_cache_map_rev_ = 0;
  bool cached_has_selected_spawn_ = false;
  bool cached_has_selected_monster_ = false;

  MapContextBrushMenuSection brush_section_;
};

} // namespace MapEditor::UI
