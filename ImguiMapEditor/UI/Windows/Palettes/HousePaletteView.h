#pragma once

#include "Core/ScopedOwnerToken.h"
#include "UI/Dialogs/EditHouseDialog.h"
#include "UI/Widgets/EntityListToolbar.h"
#include "UI/Windows/Palettes/IHardcodedPalette.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>

struct ImDrawList;

namespace MapEditor::Domain {
struct House;
}

namespace MapEditor::UI {

struct PaletteSlotColors;

/**
 * Hardcoded "House" palette matching RME Redux layout, town filter (All Towns /
 * towns / No Town), walkable SQM calculation, CRUD modals, delete confirmation,
 * House tiles / Select exit brush toggles, and full HistoryManager undo/redo.
 */
class HousePaletteView final : public IHardcodedPalette {
public:
  [[nodiscard]] std::string_view id() const noexcept override {
    return "house";
  }
  [[nodiscard]] std::string_view displayName() const noexcept override {
    return "House";
  }
  [[nodiscard]] const char *icon() const noexcept override;
  [[nodiscard]] const char *shortcutHint() const noexcept override {
    return "H";
  }

  void onActivated(const HardcodedPaletteContext &ctx) override;
  void onSessionUnbound() override;
  void onMapSessionChanged() override;
  void saveMapSessionState(Domain::MapBrushSessionState &out) const override;
  void restoreMapSessionState(const Domain::MapBrushSessionState &state,
                              const Domain::ChunkedMap *map) override;
  void renderControls(const HardcodedPaletteContext &ctx,
                      bool horizontal) override;
  void renderBody(const HardcodedPaletteContext &ctx,
                  bool horizontal) override;
  [[nodiscard]] float
  footerHeight(const HardcodedPaletteContext &ctx) const noexcept override;
  void renderFooter(const HardcodedPaletteContext &ctx) override;
  void renderModals(const HardcodedPaletteContext &ctx) override;

private:
  void selectHouse(const HardcodedPaletteContext &ctx, uint32_t houseId,
                   bool activateBrush, bool exitMode = false);
  void addHouse(const HardcodedPaletteContext &ctx);
  void requestDeleteHouse(const HardcodedPaletteContext &ctx, uint32_t houseId);
  void executeDeleteHouse(const HardcodedPaletteContext &ctx, uint32_t delId);
  void renderHouseTooltip(const Domain::ChunkedMap &map,
                          const Domain::House &house, size_t walkableSqm,
                          const std::string &formattedRent) const;
  void renderHouseCard(const HardcodedPaletteContext &ctx,
                       const Domain::House &house, int rowIndex, ImDrawList *dl,
                       float availW, float cardH,
                       const PaletteSlotColors &colors, uint32_t idCol,
                       uint32_t rentCol);
  [[nodiscard]] size_t getCachedSqm(const Domain::ChunkedMap &map,
                                    const Domain::House &house) const;

  std::array<char, 128> filterBuffer_{};
  EntitySortMode sortMode_ = EntitySortMode::DefaultAsc;
  int32_t selectedTownFilter_ = -1; // -1 = All Towns, 0 = No Town, >0 = Town ID
  uint32_t selectedHouseId_ = 0;
  bool houseExitMode_ = false;
  bool pendingActiveHouseReset_ = false;

  EditHouseDialog editDialog_;
  Core::ScopedOwner feedbackOwner_;

  mutable const Domain::ChunkedMap *cachedMap_ = nullptr;
  mutable uint32_t cachedRevision_ = 0;
  mutable std::unordered_map<uint32_t, size_t> cachedSqm_;
  mutable std::unordered_map<uint32_t, size_t> cachedFallbackSqm_;
};

} // namespace MapEditor::UI
