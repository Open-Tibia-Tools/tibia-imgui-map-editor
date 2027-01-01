#include "UI/Windows/Palettes/AllBrushesPaletteView.h"

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/FormatRules.h"
#include "Domain/Tileset/TilesetEntry.h"
#include "Services/ClientDataService.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <format>
#include <imgui.h>

namespace MapEditor::UI {
namespace {

constexpr const char *kDisabledBucketTooltip =
    "Brush type selector is disabled while 'Filter all' search is active";

[[nodiscard]] bool
shouldSplitCreatures(const HardcodedPaletteContext &ctx) noexcept {
  if (ctx.map != nullptr) {
    const auto &profile = ctx.map->getFormatProfile();
    return Domain::isProtobufServerFamily(profile.server_family) &&
           profile.usesSplitSpawns();
  }
  if (ctx.clientData != nullptr) {
    return Domain::isProtobufServerFamily(
        Domain::inferServerFamily(ctx.clientData->getDataSource()));
  }
  return false;
}

} // namespace

const char *AllBrushesPaletteView::icon() const noexcept {
  return ICON_FA_SWATCHBOOK;
}

void AllBrushesPaletteView::onSessionUnbound() {
  catalog_ = {};
  selectedBucketIndex_ = 0;
  selectedBucketName_.clear();
  cachedRegistry_ = nullptr;
  cachedNamedEpoch_ = 0;
  cachedAssignedPtr_ = nullptr;
  cachedAssignedVersion_ = 0;
  cachedSplitCreatures_ = false;
  syncedActiveBrush_ = nullptr;
  gridWidget_.setCrossPaletteBrushes({}, 0);
  gridWidget_.setTileset(nullptr);
  gridWidget_.clearSessionPointers();
}

void AllBrushesPaletteView::syncGridWidgetContext(
    const HardcodedPaletteContext &ctx) {
  gridWidget_.bindStandaloneContext(ctx.clientData, ctx.spriteManager,
                                    ctx.brushController, ctx.appSettings,
                                    ctx.brushRegistry, ctx.technicalItems);
  gridWidget_.setModeCoordinator(ctx.modeCoordinator);
  gridWidget_.setReadOnly(true);
  gridWidget_.setLocalFilterAllPtr(&filterAll_);
  gridWidget_.setCurrentPaletteName("All brushes");
  gridWidget_.setOnSettingsChanged(ctx.onSettingsChanged);
  gridWidget_.setOnJumpToBrush(
      [this](const std::string & /*paletteName*/,
             const std::string &tilesetName, const Brushes::IBrush *brush) {
        gridWidget_.clearFilter();
        if (const auto byName = findBucketIndexByName(tilesetName)) {
          selectBucket(*byName);
        } else if (const auto byBrush = findBucketIndexForBrush(brush)) {
          selectBucket(*byBrush);
        }
        if (brush) {
          syncedActiveBrush_ = brush;
          gridWidget_.selectBrush(brush, true, true);
        }
      });
}

void AllBrushesPaletteView::rebuildIfNeeded(
    const HardcodedPaletteContext &ctx) {
  const auto *reg = ctx.brushRegistry;
  const uint64_t namedEpoch = reg ? reg->getNamedBrushEpoch() : 0u;
  const bool splitCreatures = shouldSplitCreatures(ctx);
  if (reg == cachedRegistry_ && namedEpoch == cachedNamedEpoch_ &&
      ctx.assignedTilesetBrushes == cachedAssignedPtr_ &&
      ctx.assignedTilesetBrushesVersion == cachedAssignedVersion_ &&
      unassignedOnly_ == cachedUnassignedOnly_ &&
      splitCreatures == cachedSplitCreatures_) {
    return;
  }

  cachedRegistry_ = reg;
  cachedNamedEpoch_ = namedEpoch;
  cachedAssignedPtr_ = ctx.assignedTilesetBrushes;
  cachedAssignedVersion_ = ctx.assignedTilesetBrushesVersion;
  cachedUnassignedOnly_ = unassignedOnly_;
  cachedSplitCreatures_ = splitCreatures;

  catalog_ = buildAllBrushesCatalog(reg, ctx.assignedTilesetBrushes,
                                    unassignedOnly_, splitCreatures);
  ++catalogVersion_;

  gridWidget_.setCrossPaletteBrushes(catalog_.crossEntries, catalogVersion_);

  if (catalog_.buckets.empty()) {
    selectedBucketIndex_ = 0;
    gridWidget_.setTileset(nullptr);
    gridWidget_.bumpTilesetRevision();
    return;
  }

  size_t nextIdx = 0;
  bool matched = false;
  if (!selectedBucketName_.empty()) {
    for (size_t i = 0; i < catalog_.buckets.size(); ++i) {
      if (catalog_.buckets[i].type == selectedType_ &&
          catalog_.buckets[i].displayName == selectedBucketName_) {
        nextIdx = i;
        matched = true;
        break;
      }
    }
  }
  if (!matched) {
    for (size_t i = 0; i < catalog_.buckets.size(); ++i) {
      if (catalog_.buckets[i].type == selectedType_) {
        nextIdx = i;
        break;
      }
    }
  }
  selectBucket(nextIdx);
  gridWidget_.bumpTilesetRevision();
}

void AllBrushesPaletteView::selectBucket(size_t index) {
  if (index >= catalog_.buckets.size()) {
    selectedBucketIndex_ = 0;
    selectedBucketName_.clear();
    gridWidget_.setTileset(nullptr);
    return;
  }
  selectedBucketIndex_ = index;
  selectedType_ = catalog_.buckets[index].type;
  selectedBucketName_ = catalog_.buckets[index].displayName;
  gridWidget_.setTileset(catalog_.buckets[index].tileset.get());
}

std::optional<size_t> AllBrushesPaletteView::findBucketIndexForBrush(
    const Brushes::IBrush *brush) const {
  if (!brush || !cachedRegistry_) {
    return std::nullopt;
  }
  const Core::BrushId brushId = cachedRegistry_->getBrushId(brush);
  if (brushId == Core::InvalidBrushId) {
    return std::nullopt;
  }
  for (size_t i = 0; i < catalog_.buckets.size(); ++i) {
    const auto *ts = catalog_.buckets[i].tileset.get();
    if (ts && ts->containsBrushId(brushId)) {
      return i;
    }
  }
  return std::nullopt;
}

std::optional<size_t>
AllBrushesPaletteView::findBucketIndexByName(std::string_view name) const {
  if (name.empty()) {
    return std::nullopt;
  }
  for (size_t i = 0; i < catalog_.buckets.size(); ++i) {
    if (catalog_.buckets[i].displayName == name) {
      return i;
    }
  }
  return std::nullopt;
}

std::string AllBrushesPaletteView::bucketDisplayLabel(size_t index) const {
  if (index >= catalog_.buckets.size()) {
    return {};
  }
  const auto &b = catalog_.buckets[index];
  const size_t shown = b.tileset ? b.tileset->size() : 0u;
  return std::format("{} ({})##ab_bucket_{}", b.displayName, shown, index);
}

void AllBrushesPaletteView::syncActiveBrushSelection(
    const HardcodedPaletteContext &ctx) {
  if (!ctx.brushController) {
    return;
  }
  const auto *activeBrush = ctx.brushController->getCurrentBrush();
  if (activeBrush == syncedActiveBrush_) {
    return;
  }
  syncedActiveBrush_ = activeBrush;
  if (!activeBrush || gridWidget_.isGlobalFilterActive()) {
    return;
  }
  if (const auto idx = findBucketIndexForBrush(activeBrush)) {
    selectBucket(*idx);
    gridWidget_.selectBrush(activeBrush, false, false);
  }
}

void AllBrushesPaletteView::renderControls(const HardcodedPaletteContext &ctx,
                                           bool horizontal) {
  syncGridWidgetContext(ctx);
  rebuildIfNeeded(ctx);

  const bool disableBucketSelector = gridWidget_.isGlobalFilterActive();
  const PaletteToolbarOptions opts{
      .showFilterAll = true,
      .filterAllTooltip = "Filter all brush types",
      .filterAllOverride = &filterAll_,
      .searchHint = ICON_FA_MAGNIFYING_GLASS " Search brushes...",
      .searchTooltip =
          "Filter brushes by name, ID, or wildcard (*). "
          "Press Enter to select first match, Esc to clear.",
      .showUnassignedToggle = true,
      .unassignedOnly = unassignedOnly_,
  };

  auto renderToolbarAndStatus = [&]() {
    const PaletteToolbarResult res =
        gridWidget_.renderControlsWithOptions(opts, "AllBrushesToolbar");
    if (res.unassignedToggled) {
      unassignedOnly_ = !unassignedOnly_;
      rebuildIfNeeded(ctx);
    }
    if (unassignedOnly_) {
      ImGui::TextDisabled("Unassigned: %zu / %zu", catalog_.totalUnassigned,
                          catalog_.totalBrushes);
    }
  };

  if (horizontal) {
    renderToolbarAndStatus();
    ImGui::Separator();
    const float listH = ImGui::GetContentRegionAvail().y;
    if (ImGui::BeginChild("AllBrushesTilesetList", ImVec2(-1, listH),
                          ImGuiChildFlags_None)) {
      bool hoveredDisabled = false;
      ImGui::BeginDisabled(disableBucketSelector);
      for (size_t i = 0; i < catalog_.buckets.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const bool isSel = (selectedBucketIndex_ == i);
        const std::string label = bucketDisplayLabel(i);
        if (isSel) {
          ImGui::PushStyleColor(ImGuiCol_Button,
                                ImGui::GetStyle().Colors[ImGuiCol_ButtonActive]);
        }
        if (ImGui::Button(label.c_str(), ImVec2(-1, 0))) {
          selectBucket(i);
        }
        if (isSel) {
          ImGui::PopStyleColor();
        }
        if (disableBucketSelector &&
            ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
          hoveredDisabled = true;
        }
        ImGui::PopID();
      }
      ImGui::EndDisabled();
      if (hoveredDisabled) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(kDisabledBucketTooltip);
        ImGui::EndTooltip();
      }
    }
    ImGui::EndChild();
    return;
  }

  if (!catalog_.buckets.empty()) {
    if (selectedBucketIndex_ >= catalog_.buckets.size()) {
      selectBucket(0);
    }
    const std::string preview = bucketDisplayLabel(selectedBucketIndex_);
    ImGui::SetNextItemWidth(-1);
    ImGui::BeginDisabled(disableBucketSelector);
    if (ImGui::BeginCombo("##AllBrushesTilesetCombo", preview.c_str())) {
      for (size_t i = 0; i < catalog_.buckets.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const bool isSel = (selectedBucketIndex_ == i);
        const std::string label = bucketDisplayLabel(i);
        if (ImGui::Selectable(label.c_str(), isSel)) {
          selectBucket(i);
        }
        if (isSel) {
          ImGui::SetItemDefaultFocus();
        }
        ImGui::PopID();
      }
      ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if (disableBucketSelector) {
      Utils::SetTooltipOnHover(kDisabledBucketTooltip,
                               ImGuiHoveredFlags_AllowWhenDisabled);
    }
    ImGui::Spacing();
  }

  renderToolbarAndStatus();
}

void AllBrushesPaletteView::renderBody(const HardcodedPaletteContext &ctx,
                                       bool /*horizontal*/) {
  syncGridWidgetContext(ctx);
  rebuildIfNeeded(ctx);
  syncActiveBrushSelection(ctx);

  if (!ctx.brushRegistry || catalog_.buckets.empty()) {
    ImGui::TextDisabled(ICON_FA_BOX_OPEN " Load a map to browse brushes");
    return;
  }

  const auto &activeBucket = catalog_.buckets[selectedBucketIndex_];
  if (unassignedOnly_ && !gridWidget_.isGlobalFilterActive() &&
      activeBucket.tileset && activeBucket.tileset->isEmpty()) {
    ImGui::TextDisabled(
        ICON_FA_BOX_OPEN
        " All brushes in this type are assigned to XML tilesets");
    return;
  }

  gridWidget_.renderGridOnly();
}

bool AllBrushesPaletteView::jumpToBrush(const HardcodedPaletteContext &ctx,
                                        const Brushes::IBrush *brush) {
  if (!isUsableXmlBrush(brush)) {
    return false;
  }
  syncGridWidgetContext(ctx);
  rebuildIfNeeded(ctx);

  auto idx = findBucketIndexForBrush(brush);
  if (!idx && unassignedOnly_) {
    unassignedOnly_ = false;
    rebuildIfNeeded(ctx);
    idx = findBucketIndexForBrush(brush);
    if (!idx) {
      unassignedOnly_ = true;
      rebuildIfNeeded(ctx);
      return false;
    }
  }
  if (!idx) {
    return false;
  }

  filterAll_ = false;
  gridWidget_.clearFilter();
  selectBucket(*idx);
  syncedActiveBrush_ = brush;
  gridWidget_.selectBrush(brush, true, true);
  return true;
}

} // namespace MapEditor::UI
