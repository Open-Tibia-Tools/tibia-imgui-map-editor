#pragma once

#include "Brushes/BrushPickTypes.h"
#include "Domain/Position.h"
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
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services
} // namespace MapEditor

namespace MapEditor::UI {

/**
 * Collaborator owned by MapContextMenu that resolves, caches, and renders
 * the tile brush-selection actions and candidate submenus.
 */
class MapContextBrushMenuSection {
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

  struct RenderParams {
    const Core::IMapDocumentView *document = nullptr;
    const Core::ISessionHistoryView *history = nullptr;
    const Brushes::BrushController *brush_controller = nullptr;
    const Domain::Tile *current_tile = nullptr;
    Domain::Position position{};
    bool has_single_selection_context = false;
  };

  [[nodiscard]] static Utils::MenuVisualIcon resolveCandidateIcon(
      const BrushCandidate &candidate, Brushes::BrushPickMode mode,
      const char *fallback_glyph, const BrushVisualIconContext &ctx);

  void setSpriteManager(Services::SpriteManager *sprite_manager) noexcept {
    sprite_manager_ = sprite_manager;
  }
  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *technical_items) noexcept {
    technical_items_ = technical_items;
  }
  void setBrushRegistry(const Brushes::BrushRegistry *brush_registry) noexcept {
    brush_registry_ = brush_registry;
    invalidateCache();
  }
  [[nodiscard]] const Brushes::BrushRegistry *getBrushRegistry() const noexcept {
    return brush_registry_;
  }

  void invalidateCache() noexcept;
  void resetPressedHeader() noexcept { pressed_submenu_header_id_ = 0; }

  void render(const RenderParams &params, MapContextAction &out_action);

private:
  void renderCandidateSubmenu(const char *label, const char *category_icon,
                              Brushes::BrushPickMode mode,
                              const BrushCandidateGroup &group,
                              const Core::IMapDocumentView *document,
                              MapContextAction &out_action);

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
  ImGuiID pressed_submenu_header_id_ = 0;

  Services::SpriteManager *sprite_manager_ = nullptr;
  const Services::TechnicalItemRegistry *technical_items_ = nullptr;
  const Brushes::BrushRegistry *brush_registry_ = nullptr;
};

} // namespace MapEditor::UI
