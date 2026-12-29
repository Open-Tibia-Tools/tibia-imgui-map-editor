#pragma once

#include "Brushes/Core/IBrush.h"
#include "UI/Helpers/AllBrushesModel.h"
#include "UI/Widgets/TilesetGridWidget.h"
#include "UI/Windows/Palettes/IHardcodedPalette.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>

namespace MapEditor::UI {

/**
 * Hardcoded "All brushes" palette grouping every usable XML-loaded brush by
 * BrushType (Ground, Wall, Wall Decoration, Doodad, Table, Carpet, Creature)
 * with a "Show unassigned" filter for brushes not present in any XML tileset.
 */
class AllBrushesPaletteView final : public IHardcodedPalette {
public:
  [[nodiscard]] std::string_view id() const noexcept override {
    return "all_brushes";
  }
  [[nodiscard]] std::string_view displayName() const noexcept override {
    return "All brushes";
  }
  [[nodiscard]] const char *icon() const noexcept override;

  void onSessionUnbound() override;
  void renderControls(const HardcodedPaletteContext &ctx,
                      bool horizontal) override;
  void renderBody(const HardcodedPaletteContext &ctx,
                  bool horizontal) override;
  bool jumpToBrush(const HardcodedPaletteContext &ctx,
                   const Brushes::IBrush *brush) override;

  [[nodiscard]] bool isUnassignedOnly() const noexcept {
    return unassignedOnly_;
  }
  void setUnassignedOnly(bool unassignedOnly) noexcept {
    unassignedOnly_ = unassignedOnly;
  }
  [[nodiscard]] Brushes::BrushType getSelectedType() const noexcept {
    return selectedType_;
  }

private:
  void syncGridWidgetContext(const HardcodedPaletteContext &ctx);
  void rebuildIfNeeded(const HardcodedPaletteContext &ctx);
  void selectBucket(size_t index);
  void syncActiveBrushSelection(const HardcodedPaletteContext &ctx);
  [[nodiscard]] std::optional<size_t>
  findBucketIndexForBrush(const Brushes::IBrush *brush) const;
  [[nodiscard]] std::optional<size_t>
  findBucketIndexByName(std::string_view name) const;
  [[nodiscard]] std::string bucketDisplayLabel(size_t index) const;

  AllBrushesCatalog catalog_{};
  TilesetGridWidget gridWidget_{};
  size_t selectedBucketIndex_ = 0;
  Brushes::BrushType selectedType_ = Brushes::BrushType::Ground;
  std::string selectedBucketName_;
  bool unassignedOnly_ = false;
  bool filterAll_ = false;
  uint64_t catalogVersion_ = 0;

  // Fingerprint for zero-work unchanged frames
  const Brushes::BrushRegistry *cachedRegistry_ = nullptr;
  uint64_t cachedNamedEpoch_ = 0;
  const std::unordered_set<const Brushes::IBrush *> *cachedAssignedPtr_ =
      nullptr;
  uint64_t cachedAssignedVersion_ = 0;
  bool cachedUnassignedOnly_ = false;

  const Brushes::IBrush *syncedActiveBrush_ = nullptr;
};

} // namespace MapEditor::UI
