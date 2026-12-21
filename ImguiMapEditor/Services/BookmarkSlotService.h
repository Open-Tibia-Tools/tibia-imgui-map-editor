#pragma once

#include "Domain/Position.h"
#include <array>
#include <cstdint>
#include <string>

namespace MapEditor::Services {

class ConfigService;

struct BookmarkSlot {
  enum class Kind : uint8_t { None, Brush, RawItem, Position };

  Kind kind = Kind::None;
  std::string brush_name;
  uint16_t raw_item_id = 0;
  Domain::Position position{};
};

class BookmarkSlotService {
public:
  static constexpr size_t SLOT_COUNT = 10;

  BookmarkSlotService() = default;

  void setBrush(size_t slot, std::string name);
  void setRawItem(size_t slot, uint16_t itemId);
  void setPosition(size_t slot, const Domain::Position &pos);
  void clear(size_t slot);
  [[nodiscard]] const BookmarkSlot &get(size_t slot) const noexcept;

  void loadFromConfig(const ConfigService &config);
  void saveToConfig(ConfigService &config) const;

private:
  std::array<BookmarkSlot, SLOT_COUNT> slots_{};
  static const BookmarkSlot kEmptySlot;
};

} // namespace MapEditor::Services
