#pragma once

#include <cstdint>
#include <string>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
}
} // namespace Domain

namespace UI {

struct EditHouseResult {
  bool saved = false;
  uint32_t houseId = 0;
};

/**
 * Single-house modal editor matching RME Redux EditHouseDialog with Pattern A
 * CTA buttons ([Save] [Cancel]) and full HistoryManager undo/redo.
 */
class EditHouseDialog {
public:
  void open(const Domain::ChunkedMap &map, uint32_t houseId);
  void reset();
  [[nodiscard]] bool isOpen() const noexcept { return isOpen_; }

  EditHouseResult render(Domain::ChunkedMap *map,
                         Domain::History::HistoryManager *history);

private:
  bool shouldOpen_ = false;
  bool isOpen_ = false;
  uint32_t originalId_ = 0;
  char nameBuf_[128] = {};
  int editId_ = 1;
  int editRent_ = 0;
  int editTownId_ = 0;
  bool editGuildhall_ = false;
  int editClientId_ = 0;
  int editBeds_ = 0;
  std::string pendingCloseTitle_;
};

} // namespace UI
} // namespace MapEditor
