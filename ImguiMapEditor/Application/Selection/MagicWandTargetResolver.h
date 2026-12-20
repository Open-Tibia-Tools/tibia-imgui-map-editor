#pragma once
#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
class CarpetBrush;
class DoodadBrush;
class GroundBrush;
class TableBrush;
class WallBrush;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
class Item;
class Tile;
} // namespace Domain

namespace Services {
class ClientDataService;
}

namespace AppLogic {

class MagicWandVisualMatcher;

enum class MagicWandTargetKind : uint8_t {
  None,
  GroundBrush,
  WallBrush,
  CarpetBrush,
  TableBrush,
  DoodadBrush,
  ItemFamily,
  Creature,
};

struct MagicWandTarget {
  MagicWandTargetKind kind = MagicWandTargetKind::None;
  Domain::Position origin;
  const Brushes::GroundBrush *ground_brush = nullptr;
  const Brushes::WallBrush *wall_brush = nullptr;
  std::vector<const Brushes::WallBrush *> wall_family;
  const Brushes::CarpetBrush *carpet_brush = nullptr;
  const Brushes::TableBrush *table_brush = nullptr;
  const Brushes::DoodadBrush *doodad_brush = nullptr;
  std::string primary_name;
  std::string item_name;
  std::string creature_name;
  uint16_t item_id = 0;
  uint32_t client_id = 0;
  uint32_t first_sprite_id = 0;
  bool clicked_ground_slot = false;
  bool match_by_name = false;
  bool show_creatures = true;
  bool show_spawns = true;

  [[nodiscard]] bool isValid() const noexcept {
    return kind != MagicWandTargetKind::None;
  }

  [[nodiscard]] std::string displayLabel() const;
};

/**
 * Resolves a clicked entity/tile into a REDUX-parity Magic Wand target
 * (GroundBrush with border ownership, Wall/Carpet/Table/Doodad brush,
 * ItemFamily by case-insensitive name or exact ID fallback, or Creature),
 * and evaluates tile matching / selection entry collection.
 */
struct MagicWandTargetResolver {
  [[nodiscard]] static bool namesEqualCI(std::string_view a,
                                         std::string_view b) noexcept;

  [[nodiscard]] static std::string_view
  getItemName(const Domain::Item *item,
              const Services::ClientDataService *client_data) noexcept;

  [[nodiscard]] static bool
  tileHasWallOrDoor(const Domain::Tile &tile,
                    const Brushes::BrushRegistry *registry,
                    const Services::ClientDataService *client_data);

  [[nodiscard]] static MagicWandTarget
  resolve(const Domain::ChunkedMap &map,
          const Domain::Selection::SelectionEntry &hit,
          const Domain::Position &fallback_pos,
          const Brushes::BrushRegistry *registry,
          const Services::ClientDataService *client_data, bool show_creatures,
          bool show_spawns);

  [[nodiscard]] static bool
  groundBelongsToPatch(const Domain::Tile &tile, const MagicWandTarget &target,
                       const Brushes::BrushRegistry *registry,
                       const Services::ClientDataService *client_data,
                       const MagicWandVisualMatcher *visual_matcher = nullptr);

  [[nodiscard]] static bool
  collectTileMatches(const Domain::Tile &tile, const MagicWandTarget &target,
                     bool select_ground_slot,
                     const Brushes::BrushRegistry *registry,
                     const Services::ClientDataService *client_data,
                     std::vector<Domain::Selection::SelectionEntry> &out,
                     const MagicWandVisualMatcher *visual_matcher = nullptr);

  [[nodiscard]] static bool
  collectGroundBorderMatches(const Domain::Tile &tile,
                             const MagicWandTarget &target,
                             const Brushes::BrushRegistry *registry,
                             const Services::ClientDataService *client_data,
                             std::vector<Domain::Selection::SelectionEntry> &out,
                             const MagicWandVisualMatcher *visual_matcher = nullptr);
};

} // namespace AppLogic
} // namespace MapEditor
