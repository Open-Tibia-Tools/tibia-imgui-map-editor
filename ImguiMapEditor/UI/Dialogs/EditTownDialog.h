#pragma once

#include "UI/Utils/UIUtils.h"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
}
} // namespace Domain

namespace Core {
class ICanvasModeService;
}

namespace Brushes {
class BrushController;
}

namespace UI {

struct EditTownResult {
  bool saved = false;
  uint32_t townId = 0;
};

/**
 * Single-town modal editor (Create / Edit) matching RME Redux EditTownDialog,
 * using TownTempleBrush for Pick from Map, ID-change house warning, Pattern A
 * CTA buttons ([Create/Save] [Cancel]), and full HistoryManager undo/redo.
 */
class EditTownDialog {
public:
  void openCreate(const Domain::ChunkedMap &map);
  void openEdit(const Domain::ChunkedMap &map, uint32_t townId);
  void reset(Brushes::BrushController *brushController = nullptr,
             Core::ICanvasModeService *modeCoordinator = nullptr);
  [[nodiscard]] bool isOpen() const noexcept { return isOpen_; }
  [[nodiscard]] bool isPicking() const noexcept { return isPicking_; }
  void setEditId(uint32_t id) noexcept;
  [[nodiscard]] static std::optional<uint32_t>
  parseTownId(std::string_view text) noexcept;

  void startPickFromMap(Brushes::BrushController *brushController,
                        Core::ICanvasModeService *modeCoordinator = nullptr);

  EditTownResult render(Domain::ChunkedMap *map,
                        Domain::History::HistoryManager *history,
                        Brushes::BrushController *brushController,
                        Core::ICanvasModeService *modeCoordinator = nullptr);

private:
  void commitSave(Domain::ChunkedMap *map,
                  Domain::History::HistoryManager *history,
                  bool updateHouses, EditTownResult &result);
  void renderIdChangeWarning(Domain::ChunkedMap *map,
                             Domain::History::HistoryManager *history,
                             EditTownResult &result);
  void renderFormFields(const Domain::ChunkedMap &map,
                        Brushes::BrushController *brushController,
                        Core::ICanvasModeService *modeCoordinator,
                        bool justOpened);
  [[nodiscard]] bool renderValidationStatus(const Domain::ChunkedMap &map,
                                            bool &outIdChanged,
                                            std::string &outDisabledReason) const;
  void renderFooterButtons(Domain::ChunkedMap *map,
                           Domain::History::HistoryManager *history,
                           bool canSave, bool idChanged,
                           std::string_view disabledReason, bool justOpened,
                           EditTownResult &result);

  bool shouldOpen_ = false;
  bool isOpen_ = false;
  bool isPicking_ = false;
  bool isCreateMode_ = false;
  bool shouldOpenIdWarning_ = false;
  bool idWarningOpen_ = false;

  uint32_t originalId_ = 0;
  std::array<char, 128> nameBuf_{};
  std::array<char, 32> idBuf_{};
  uint32_t editId_ = 1;
  int editX_ = 0;
  int editY_ = 0;
  int editZ_ = 7;
  uint64_t pickGeneration_ = 0;
  Utils::DialogEscapeGuard escape_guard_{};
  Utils::DialogEscapeGuard id_warning_escape_guard_{};
};

} // namespace UI
} // namespace MapEditor
