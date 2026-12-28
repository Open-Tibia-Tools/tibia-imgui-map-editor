#pragma once

#include <cstdint>
#include <functional>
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
  [[nodiscard]] uint32_t getEditId() const noexcept { return editId_; }
  [[nodiscard]] static std::optional<uint32_t>
  parseTownId(std::string_view text) noexcept;

  EditTownResult render(Domain::ChunkedMap *map,
                        Domain::History::HistoryManager *history,
                        Brushes::BrushController *brushController,
                        const std::function<void(int, const std::string &)> &onNotify,
                        Core::ICanvasModeService *modeCoordinator = nullptr);

private:
  friend struct PaletteModalDrainTestAccess;

  void startPickFromMap(
      Brushes::BrushController *brushController,
      const std::function<void(int, const std::string &)> &onNotify,
      Core::ICanvasModeService *modeCoordinator = nullptr);
  void commitSave(Domain::ChunkedMap *map,
                  Domain::History::HistoryManager *history,
                  bool updateHouses, EditTownResult &result);
  void renderIdChangeWarning(Domain::ChunkedMap *map,
                             Domain::History::HistoryManager *history,
                             EditTownResult &result);
  void renderFormFields(
      const Domain::ChunkedMap &map, Brushes::BrushController *brushController,
      const std::function<void(int, const std::string &)> &onNotify,
      Core::ICanvasModeService *modeCoordinator);
  [[nodiscard]] bool renderValidationStatus(const Domain::ChunkedMap &map,
                                            bool &outIdChanged) const;
  void renderFooterButtons(Domain::ChunkedMap *map,
                           Domain::History::HistoryManager *history,
                           bool canSave, bool idChanged,
                           EditTownResult &result);

  bool shouldOpen_ = false;
  bool isOpen_ = false;
  bool isPicking_ = false;
  bool isCreateMode_ = false;
  bool shouldOpenIdWarning_ = false;
  bool idWarningOpen_ = false;

  uint32_t originalId_ = 0;
  char nameBuf_[128] = {};
  char idBuf_[32] = {};
  uint32_t editId_ = 1;
  int editX_ = 0;
  int editY_ = 0;
  int editZ_ = 7;
  uint64_t pickGeneration_ = 0;
  std::string pendingCloseTitle_;
  std::string pendingCloseIdWarningTitle_;
};

} // namespace UI
} // namespace MapEditor
