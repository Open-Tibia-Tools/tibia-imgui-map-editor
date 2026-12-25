#pragma once

#include "Domain/Position.h"
#include <cstdint>
#include <span>

namespace MapEditor {

namespace Brushes {
class BrushSystem;
}

namespace Domain {
class ChunkedMap;
}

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
  [[nodiscard]] virtual Services::ClientDataService *getClientData() const = 0;
  [[nodiscard]] virtual const Services::ViewSettings *
  getViewSettings() const noexcept = 0;
  [[nodiscard]] virtual Brushes::BrushSystem *
  getBrushSystem() const noexcept = 0;

  // Dirty / mutation notifications
  virtual void setModified(bool modified) = 0;
  [[nodiscard]] virtual uint64_t getMapMutationEpoch() const noexcept = 0;
  virtual void
  notifyTilesMutated(std::span<const Domain::Position> positions) = 0;

protected:
  IMapDocumentView() = default;
  IMapDocumentView(const IMapDocumentView &) = default;
  IMapDocumentView &operator=(const IMapDocumentView &) = default;
  IMapDocumentView(IMapDocumentView &&) = default;
  IMapDocumentView &operator=(IMapDocumentView &&) = default;
};

} // namespace Core
} // namespace MapEditor
