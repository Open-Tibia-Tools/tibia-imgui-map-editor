#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <type_traits>

namespace MapEditor {

namespace Brushes {
class BrushSystem;
}

namespace Domain {
class ChunkedMap;
struct Position;
} // namespace Domain

namespace Services {
class ClientDataService;
struct ViewSettings;
} // namespace Services

namespace Core {

/**
 * Narrow role interface for map document access, document-scoped services,
 * and tile mutation / dirty-state notifications.
 */
class IMapDocumentView {
public:
  virtual ~IMapDocumentView() = default;

  // Map & document-scoped service access
  [[nodiscard]] virtual Domain::ChunkedMap *getMap() = 0;
  [[nodiscard]] virtual const Domain::ChunkedMap *getMap() const = 0;
  [[nodiscard]] virtual const Services::ClientDataService *
  getClientData() const = 0;
  [[nodiscard]] virtual const Services::ViewSettings *
  getViewSettings() const noexcept = 0;
  [[nodiscard]] virtual Brushes::BrushSystem *
  getBrushSystem() const noexcept = 0;

  // Dirty / mutation notifications
  virtual void setModified(bool modified) = 0;
  [[nodiscard]] virtual uint64_t getMapMutationEpoch() const noexcept = 0;

  template <std::ranges::contiguous_range RangeT>
    requires std::same_as<
        std::remove_cv_t<std::ranges::range_value_t<RangeT>>,
        Domain::Position>
  void notifyTilesMutated(const RangeT &positions) {
    notifyTilesMutatedRange(std::ranges::data(positions),
                            std::ranges::size(positions));
  }

  void notifyTilesMutated(const Domain::Position *positions, size_t count) {
    notifyTilesMutatedRange(positions, count);
  }

  template <std::ranges::contiguous_range RangeT>
    requires std::same_as<
        std::remove_cv_t<std::ranges::range_value_t<RangeT>>,
        Domain::Position>
  void notifyTilesVisualRollback(const RangeT &positions) {
    notifyTilesVisualRollbackRange(std::ranges::data(positions),
                                   std::ranges::size(positions));
  }

  void notifyTilesVisualRollback(const Domain::Position *positions,
                                 size_t count) {
    notifyTilesVisualRollbackRange(positions, count);
  }

protected:
  virtual void notifyTilesMutatedRange(const Domain::Position *positions,
                                       size_t count) = 0;
  virtual void notifyTilesVisualRollbackRange(
      const Domain::Position * /*positions*/, size_t /*count*/) {}

  IMapDocumentView() = default;
  IMapDocumentView(const IMapDocumentView &) = default;
  IMapDocumentView &operator=(const IMapDocumentView &) = default;
  IMapDocumentView(IMapDocumentView &&) = default;
  IMapDocumentView &operator=(IMapDocumentView &&) = default;
};

} // namespace Core
} // namespace MapEditor
