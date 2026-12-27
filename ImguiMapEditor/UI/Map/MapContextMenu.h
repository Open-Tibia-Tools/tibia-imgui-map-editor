#pragma once

#include "Brushes/BrushPickTypes.h"
#include "Domain/Position.h"
#include "Services/Properties/PropertyTargetResolver.h"
#include "UI/Map/MapContextAction.h"
#include "UI/Utils/MenuIconWidgets.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <imgui.h>
#include <string>
#include <vector>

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
  static constexpr size_t kBrushOptionCount = 14;

  struct BrushCandidate {
    Brushes::ResolvedBrushSelection selection;
    std::string name;
  };

  struct BrushVisualIconContext {
    const Core::IMapDocumentView *document = nullptr;
    Services::SpriteManager *sprite_manager = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
  };

  [[nodiscard]] static Utils::MenuVisualIcon resolveBrushCandidateIcon(
      const BrushCandidate &candidate, BrushPickMode mode,
      const char *fallback_glyph, const BrushVisualIconContext &ctx);

  struct BrushCandidateGroup {
    std::vector<BrushCandidate> candidates;
    size_t primaryIndex = 0;

    [[nodiscard]] bool empty() const noexcept { return candidates.empty(); }
    [[nodiscard]] size_t size() const noexcept { return candidates.size(); }
    [[nodiscard]] size_t resolvedPrimaryIndex() const noexcept {
      return primaryIndex < candidates.size() ? primaryIndex : 0u;
    }
    void clear() noexcept {
      candidates.clear();
      primaryIndex = 0;
    }
  };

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
    sprite_manager_ = sprite_manager;
  }
  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *technical_items) {
    technical_items_ = technical_items;
  }
  void setBrushRegistry(const Brushes::BrushRegistry *brush_registry) {
    brush_registry_ = brush_registry;
    invalidateCandidatesCache();
  }

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }

private:
  void renderClipboardActions(const RenderContext &ctx,
                              MapContextAction &out_action);
  void renderItemActions(
      const RenderContext &ctx,
      const Services::Properties::ContextMenuTargetInfo &target_info,
      MapContextAction &out_action);
  void renderBrushSelectionActions(const RenderContext &ctx,
                                   MapContextAction &out_action);
  void renderBrushCandidateSubmenu(const char *label, const char *category_icon,
                                   BrushPickMode mode,
                                   const BrushCandidateGroup &group,
                                   const Core::IMapDocumentView *document,
                                   MapContextAction &out_action);
  void renderTileActions(
      const Services::Properties::ContextMenuTargetInfo &target_info,
      MapContextAction &out_action);
  void invalidateCandidatesCache() noexcept;
  void invalidateBulkSpawnCache() noexcept;
  void refreshBulkSpawnCache(const Core::IMapDocumentView *document,
                             const Core::ISessionHistoryView *history) noexcept;

  bool is_open_ = false;
  Domain::Position position_{};
  const Domain::Tile *current_tile_ = nullptr;
  const Domain::Item *selected_item_ = nullptr;
  bool has_single_selection_context_ = false;

  std::array<BrushCandidateGroup, kBrushOptionCount> cached_candidates_{};
  bool candidates_cache_valid_ = false;
  const Domain::ChunkedMap *candidates_cache_map_ = nullptr;
  Domain::Position candidates_cache_pos_{};
  const Domain::Tile *candidates_cache_tile_ = nullptr;
  const Domain::Item *candidates_cache_item_ = nullptr;
  uint8_t candidates_cache_sel_type_ = 0;
  uint32_t candidates_cache_map_rev_ = 0;
  uint64_t candidates_cache_map_epoch_ = 0;
  uint64_t candidates_cache_brush_epoch_ = 0;

  bool bulk_spawn_cache_valid_ = false;
  const Domain::ChunkedMap *bulk_spawn_cache_map_ = nullptr;
  uint64_t bulk_spawn_cache_sel_rev_ = 0;
  uint64_t bulk_spawn_cache_map_epoch_ = 0;
  uint32_t bulk_spawn_cache_map_rev_ = 0;
  bool cached_has_selected_spawn_ = false;
  bool cached_has_selected_monster_ = false;
  ImGuiID pressed_submenu_header_id_ = 0;

  Services::SpriteManager *sprite_manager_ = nullptr;
  const Services::TechnicalItemRegistry *technical_items_ = nullptr;
  const Brushes::BrushRegistry *brush_registry_ = nullptr;
};

} // namespace MapEditor::UI
