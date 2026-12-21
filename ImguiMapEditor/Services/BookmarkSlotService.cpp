#include "Services/BookmarkSlotService.h"

#include "Services/ConfigService.h"
#include <charconv>
#include <format>
#include <string_view>

namespace MapEditor::Services {

namespace {

std::string slotKey(size_t slot) {
  return "hotkey_slot_" + std::to_string(slot);
}

bool parseInt(std::string_view token, int &out) {
  const auto [ptr, ec] =
      std::from_chars(token.data(), token.data() + token.size(), out);
  return ec == std::errc{} && ptr == token.data() + token.size();
}

BookmarkSlot parseSlotValue(std::string_view value) {
  BookmarkSlot slot;
  if (value.empty() || value == "NONE") {
    return slot;
  }
  if (value.starts_with("BRUSH ")) {
    const auto name = value.substr(6);
    if (!name.empty()) {
      slot.kind = BookmarkSlot::Kind::Brush;
      slot.brush_name = std::string(name);
    }
    return slot;
  }
  if (value.starts_with("RAW ")) {
    int itemId = 0;
    if (parseInt(value.substr(4), itemId) && itemId > 0 && itemId <= 0xFFFF) {
      slot.kind = BookmarkSlot::Kind::RawItem;
      slot.raw_item_id = static_cast<uint16_t>(itemId);
    }
    return slot;
  }
  if (value.starts_with("POS ")) {
    std::string_view rest = value.substr(4);
    const size_t sp1 = rest.find(' ');
    if (sp1 == std::string_view::npos) return slot;
    const size_t sp2 = rest.find(' ', sp1 + 1);
    if (sp2 == std::string_view::npos) return slot;
    int x = 0;
    int y = 0;
    int z = 0;
    if (parseInt(rest.substr(0, sp1), x) &&
        parseInt(rest.substr(sp1 + 1, sp2 - sp1 - 1), y) &&
        parseInt(rest.substr(sp2 + 1), z) && z >= 0 && z <= 15) {
      slot.kind = BookmarkSlot::Kind::Position;
      slot.position = Domain::Position(x, y, static_cast<int16_t>(z));
    }
    return slot;
  }
  return slot;
}

std::string serializeSlotValue(const BookmarkSlot &slot) {
  switch (slot.kind) {
  case BookmarkSlot::Kind::Brush:
    return slot.brush_name.empty() ? "NONE" : ("BRUSH " + slot.brush_name);
  case BookmarkSlot::Kind::RawItem:
    return slot.raw_item_id > 0 ? std::format("RAW {}", slot.raw_item_id)
                                : "NONE";
  case BookmarkSlot::Kind::Position:
    return std::format("POS {} {} {}", slot.position.x, slot.position.y,
                       slot.position.z);
  case BookmarkSlot::Kind::None:
    break;
  }
  return "NONE";
}

} // namespace

const BookmarkSlot BookmarkSlotService::kEmptySlot{};

void BookmarkSlotService::setBrush(size_t slot, std::string name) {
  if (slot >= SLOT_COUNT) return;
  if (name.empty()) {
    slots_[slot] = {};
    return;
  }
  slots_[slot] = BookmarkSlot{
      .kind = BookmarkSlot::Kind::Brush,
      .brush_name = std::move(name),
  };
}

void BookmarkSlotService::setRawItem(size_t slot, uint16_t itemId) {
  if (slot >= SLOT_COUNT) return;
  if (itemId == 0) {
    slots_[slot] = {};
    return;
  }
  slots_[slot] = BookmarkSlot{
      .kind = BookmarkSlot::Kind::RawItem,
      .raw_item_id = itemId,
  };
}

void BookmarkSlotService::setPosition(size_t slot,
                                      const Domain::Position &pos) {
  if (slot >= SLOT_COUNT) return;
  slots_[slot] = BookmarkSlot{
      .kind = BookmarkSlot::Kind::Position,
      .position = pos,
  };
}

void BookmarkSlotService::clear(size_t slot) {
  if (slot >= SLOT_COUNT) return;
  slots_[slot] = {};
}

const BookmarkSlot &BookmarkSlotService::get(size_t slot) const noexcept {
  return slot < SLOT_COUNT ? slots_[slot] : kEmptySlot;
}

void BookmarkSlotService::loadFromConfig(const ConfigService &config) {
  for (size_t i = 0; i < SLOT_COUNT; ++i) {
    slots_[i] = parseSlotValue(config.get<std::string>(slotKey(i), "NONE"));
  }
}

void BookmarkSlotService::saveToConfig(ConfigService &config) const {
  for (size_t i = 0; i < SLOT_COUNT; ++i) {
    config.set(slotKey(i), serializeSlotValue(slots_[i]));
  }
}

} // namespace MapEditor::Services
