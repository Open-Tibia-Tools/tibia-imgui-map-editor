#pragma once

#include "UI/Utils/UIUtils.h"
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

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
  void renderFormFields(const Domain::ChunkedMap &map, bool justOpened);
  [[nodiscard]] bool renderValidationStatus(const Domain::ChunkedMap &map,
                                            uint32_t &outNewId,
                                            bool &outIdChanged,
                                            std::string_view &outDisabledReason) const;
  void commitSave(Domain::ChunkedMap *map,
                  Domain::History::HistoryManager *history, uint32_t newId,
                  bool idChanged, EditHouseResult &result);
  void renderFooterButtons(Domain::ChunkedMap *map,
                           Domain::History::HistoryManager *history,
                           bool canSave, std::string_view saveDisabledReason,
                           uint32_t newId, bool idChanged, bool justOpened,
                           EditHouseResult &result);

  bool shouldOpen_ = false;
  bool isOpen_ = false;
  uint32_t originalId_ = 0;
  std::array<char, 128> nameBuf_{};
  int editId_ = 1;
  int editRent_ = 0;
  int editTownId_ = 0;
  bool editGuildhall_ = false;
  int editClientId_ = 0;
  int editBeds_ = 0;
  Utils::DialogEscapeGuard escape_guard_{};
};

} // namespace UI
} // namespace MapEditor
