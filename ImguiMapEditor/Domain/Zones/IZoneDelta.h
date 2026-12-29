#pragma once

#include "Domain/Position.h"
#include <cstddef>
#include <string_view>
#include <vector>

namespace MapEditor::Domain {

class IZoneStore;

class IZoneDelta {
public:
  virtual ~IZoneDelta() = default;

  [[nodiscard]] virtual std::string_view systemId() const noexcept = 0;
  virtual void applyUndo(IZoneStore &store) const = 0;
  virtual void applyRedo(IZoneStore &store) const = 0;
  [[nodiscard]] virtual bool changed() const noexcept = 0;
  [[nodiscard]] virtual size_t memsize() const noexcept = 0;
  virtual void appendAffectedPositions(std::vector<Position> &out) const = 0;
};

} // namespace MapEditor::Domain
