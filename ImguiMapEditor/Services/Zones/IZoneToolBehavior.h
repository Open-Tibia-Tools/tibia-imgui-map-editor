#pragma once

#include "Domain/Position.h"
#include <cstdint>
#include <string_view>

namespace MapEditor::Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::Services {

class IZoneToolBehavior {
public:
  virtual ~IZoneToolBehavior() = default;

  [[nodiscard]] virtual std::string_view systemId() const noexcept = 0;
  virtual void setActiveZoneId(uint16_t zone_id) = 0;
  [[nodiscard]] virtual uint16_t activeZoneId() const noexcept = 0;

  [[nodiscard]] virtual bool canDraw(const Domain::ChunkedMap &map,
                                     const Domain::Position &pos) const = 0;
  virtual bool draw(Domain::ChunkedMap &map, const Domain::Position &pos,
                    Domain::History::HistoryManager *history = nullptr) = 0;
  virtual bool undraw(Domain::ChunkedMap &map, const Domain::Position &pos,
                      Domain::History::HistoryManager *history = nullptr) = 0;
};

} // namespace MapEditor::Services
