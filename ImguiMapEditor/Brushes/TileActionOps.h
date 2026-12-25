#pragma once

#include "Domain/Position.h"
#include <functional>
#include <optional>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class Item;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class BrushSettingsService;
class ClientDataService;
} // namespace MapEditor::Services

namespace MapEditor::Brushes {

class BrushRegistry;

/**
 * Stateless tile-level item/door/creature rotation and door-switching operations.
 * `canRotateItemAt`/`rotateItemAt` and `canSwitchDoorAt`/`switchDoorAt` share
 * unified target-resolution helpers so predicates and mutations never drift.
 */
class TileActionOps {
public:
  using NotifyCallback =
      std::function<void(const std::vector<Domain::Position> &)>;

  struct Context {
    Domain::ChunkedMap *map = nullptr;
    Domain::History::HistoryManager *history = nullptr;
    const BrushRegistry *registry = nullptr;
    const Services::ClientDataService *clientData = nullptr;
    const Services::BrushSettingsService *settings = nullptr;
    const NotifyCallback *onTilesMutated = nullptr;
  };

  [[nodiscard]] static bool
  canSwitchDoorAt(const Context &ctx, const Domain::Position &pos,
                  const Domain::Item *preferredItem = nullptr);
  static bool switchDoorAt(const Context &ctx, const Domain::Position &pos,
                           const Domain::Item *preferredItem = nullptr);
  [[nodiscard]] static std::optional<bool>
  getDoorOpenStateAt(const Context &ctx, const Domain::Position &pos,
                     const Domain::Item *preferredItem = nullptr);

  [[nodiscard]] static bool
  canRotateItemAt(const Context &ctx, const Domain::Position &pos,
                  const Domain::Item *preferredItem = nullptr);
  static bool rotateItemAt(const Context &ctx, const Domain::Position &pos,
                           const Domain::Item *preferredItem = nullptr,
                           bool backwards = false);
  static bool rotateCreatureAt(const Context &ctx, const Domain::Position &pos,
                               bool backwards = false);
};

} // namespace MapEditor::Brushes
