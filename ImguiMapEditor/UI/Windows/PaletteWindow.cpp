#include "UI/Windows/PaletteWindow.h"

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Domain/Palette/Palette.h"
#include "Domain/Tileset/TilesetEntry.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "IO/TilesetXmlWriter.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <format>
#include <imgui.h>
#include <spdlog/spdlog.h>

namespace MapEditor::UI {

namespace {

constexpr const char *kDisabledTilesetTooltip =
    "Tileset selector is disabled while 'Filter all' search is active";

} // namespace

PaletteWindow::PaletteWindow(const std::string &paletteName)
    : paletteName_(paletteName) {
  gridWidget_.setCurrentPaletteName(paletteName_);
}

PaletteWindow::~PaletteWindow() = default;

void PaletteWindow::initialize(
    Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager,
    Brushes::BrushController *brushController,
    Domain::Tileset::TilesetRegistry &tilesetRegistry,
    Domain::Palette::PaletteRegistry &paletteRegistry,
    Services::AppSettings *appSettings,
    const Brushes::BrushRegistry *brushRegistry) {
  clientData_ = clientData;
  spriteManager_ = spriteManager;
  brushController_ = brushController;
  if (appSettings) {
    appSettings_ = appSettings;
  }
  if (brushRegistry) {
    brushRegistry_ = brushRegistry;
  }
  tilesetRegistry_ = &tilesetRegistry;
  paletteRegistry_ = &paletteRegistry;

  gridWidget_.setCurrentPaletteName(paletteName_);
  gridWidget_.initialize(clientData_, spriteManager_, brushController_,
                         *tilesetRegistry_, appSettings_, brushRegistry_);

  // Fallback local double-click handler when PaletteWindowManager jump hook
  // is not explicitly attached.
  gridWidget_.setOnBrushDoubleClicked(
      [this](const std::string &tilesetName, const std::string &brushName) {
        handleJumpToTileset(tilesetName, brushName);
      });

  // Wire up tileset modification callback for auto-save
  auto *tilesetReg = tilesetRegistry_;
  gridWidget_.setOnTilesetModified(
      [tilesetReg](const Domain::Tileset::Tileset &tileset) {
        if (!tilesetReg) {
          return;
        }
        auto *resolvedTileset =
            tilesetReg->getTilesetBySourceFile(tileset.getSourceFile());
        if (!resolvedTileset) {
          return;
        }
        if (!resolvedTileset->getSourceFile().empty()) {
          spdlog::info("[PaletteWindow] Saving tileset '{}' to: {}",
                       resolvedTileset->getName(),
                       resolvedTileset->getSourceFile().string());
          const bool success = IO::TilesetXmlWriter::write(
              resolvedTileset->getSourceFile(), *resolvedTileset);
          if (success) {
            resolvedTileset->clearDirty();
            spdlog::info("[PaletteWindow] Saved successfully");
          } else {
            spdlog::error("[PaletteWindow] Failed to save tileset");
          }
        } else {
          spdlog::warn("[PaletteWindow] Tileset '{}' has no source file set",
                       resolvedTileset->getName());
        }
      });

  palette_ = paletteRegistry_->getPalette(paletteName_);
  refreshTilesetList();
  initialized_ = true;
}

void PaletteWindow::setBrushRegistry(
    const Brushes::BrushRegistry *brushRegistry) {
  brushRegistry_ = brushRegistry;
  gridWidget_.setBrushRegistry(brushRegistry);
}

void PaletteWindow::setOnSettingsChanged(std::function<void()> callback) {
  gridWidget_.setOnSettingsChanged(std::move(callback));
}

void PaletteWindow::setOnJumpToBrush(BrushJumpCallback callback) {
  gridWidget_.setOnJumpToBrush(std::move(callback));
}

void PaletteWindow::setCrossPaletteBrushes(
    std::span<const PaletteCrossBrushEntry> brushes, uint64_t version) {
  gridWidget_.setCrossPaletteBrushes(brushes, version);
}

void PaletteWindow::clearSessionPointers() {
  clientData_ = nullptr;
  spriteManager_ = nullptr;
  palette_ = nullptr;
  tilesetNames_.clear();
  selectedTilesetIndex_ = 0;
  syncedActiveBrush_ = nullptr;
  gridWidget_.setCrossPaletteBrushes({}, 0);
  gridWidget_.setTileset(nullptr);
  gridWidget_.clearSessionPointers();
}

void PaletteWindow::refreshTilesetList() {
  tilesetNames_.clear();

  if (!palette_) {
    spdlog::warn("[PaletteWindow] Palette '{}' not found in registry",
                 paletteName_);
    gridWidget_.setTileset(nullptr);
    return;
  }

  tilesetNames_ = palette_->getTilesetNames();

  if (!tilesetNames_.empty()) {
    const size_t clampedIndex = std::min(
        static_cast<size_t>(std::max(0, selectedTilesetIndex_)),
        tilesetNames_.size() - 1);
    selectTileset(clampedIndex);
  } else {
    selectedTilesetIndex_ = 0;
    gridWidget_.setTileset(nullptr);
  }
}

void PaletteWindow::selectTileset(size_t index) {
  if (index >= tilesetNames_.size()) {
    return;
  }

  selectedTilesetIndex_ = static_cast<int>(index);
  Domain::Tileset::Tileset *tileset = getTilesetAt(index);
  gridWidget_.setTileset(tileset);
}

void PaletteWindow::handleJumpToTileset(const std::string &tilesetName,
                                        const std::string &brushName) {
  gridWidget_.clearFilter();

  for (size_t i = 0; i < tilesetNames_.size(); ++i) {
    if (tilesetNames_[i] == tilesetName) {
      selectTileset(i);
      break;
    }
  }

  gridWidget_.selectBrush(brushName, true, true);
  focusRequested_ = true;
}

void PaletteWindow::jumpToBrush(const std::string &tilesetName,
                                const Brushes::IBrush *brush) {
  gridWidget_.clearFilter();

  bool switched = false;
  if (!tilesetName.empty()) {
    for (size_t i = 0; i < tilesetNames_.size(); ++i) {
      if (tilesetNames_[i] == tilesetName) {
        selectTileset(i);
        switched = true;
        break;
      }
    }
  }
  if (!switched && brush) {
    if (const auto index = findTilesetIndexForBrush(brush)) {
      selectTileset(*index);
    }
  }

  if (brush) {
    syncedActiveBrush_ = brush;
    if (brushController_) {
      brushController_->setBrush(const_cast<Brushes::IBrush *>(brush));
    }
    gridWidget_.selectBrush(brush, true, true);
  }
  focusRequested_ = true;
}

bool PaletteWindow::render() {
  if (!visible_ || !initialized_) {
    return true;
  }

  const std::string windowTitle =
      std::format("{} {}##{}", ICON_FA_PALETTE, paletteName_, paletteName_);

  ImGui::SetNextWindowSize(ImVec2(350, 450), ImGuiCond_FirstUseEver);
  if (focusRequested_) {
    ImGui::SetNextWindowFocus();
    focusRequested_ = false;
  }

  bool windowOpen = true;
  if (ImGui::Begin(windowTitle.c_str(), &windowOpen)) {
    const bool globalFilterActive = gridWidget_.isGlobalFilterActive();
    if (tilesetNames_.empty() && !globalFilterActive) {
      ImGui::TextDisabled(ICON_FA_BOX_OPEN " No tilesets in this palette");
    } else {
      syncActiveBrushSelection();

      const ImVec2 availableSize = ImGui::GetContentRegionAvail();
      const bool useHorizontalLayout = availableSize.x > availableSize.y * 1.3f;
      const float controlsPanelWidth =
          std::clamp(availableSize.x * 0.32f, 160.0f, 210.0f);

      if (useHorizontalLayout) {
        if (ImGui::BeginChild("ControlsPanel", ImVec2(controlsPanelWidth, -1),
                              ImGuiChildFlags_Borders)) {
          gridWidget_.renderControlsOnly(true);
          ImGui::Separator();

          const bool disableLocalSelector = gridWidget_.isGlobalFilterActive();
          const float tilesetListHeight = ImGui::GetContentRegionAvail().y;
          if (ImGui::BeginChild("TilesetList", ImVec2(-1, tilesetListHeight),
                                ImGuiChildFlags_None)) {
            bool hoveredDisabled = false;
            ImGui::BeginDisabled(disableLocalSelector);
            for (size_t i = 0; i < tilesetNames_.size(); ++i) {
              const bool isSelected =
                  (selectedTilesetIndex_ == static_cast<int>(i));
              const auto label = getTilesetDisplayLabel(i);

              if (isSelected) {
                ImGui::PushStyleColor(
                    ImGuiCol_Button,
                    ImGui::GetStyle().Colors[ImGuiCol_ButtonActive]);
              }

              if (ImGui::Button(label.c_str(), ImVec2(-1, 0))) {
                selectTileset(i);
              }

              if (isSelected) {
                ImGui::PopStyleColor();
              }

              if (disableLocalSelector &&
                  ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                hoveredDisabled = true;
              }
            }
            ImGui::EndDisabled();
            if (hoveredDisabled) {
              ImGui::BeginTooltip();
              ImGui::TextUnformatted(kDisabledTilesetTooltip);
              ImGui::EndTooltip();
            }
          }
          ImGui::EndChild();
        }
        ImGui::EndChild();

        ImGui::SameLine();

        if (ImGui::BeginChild("GridPanel", ImVec2(0, -1),
                              ImGuiChildFlags_None)) {
          gridWidget_.renderGridOnly();
        }
        ImGui::EndChild();
      } else {
        const bool disableLocalSelector = gridWidget_.isGlobalFilterActive();
        ImGui::SetNextItemWidth(-1);
        if (selectedTilesetIndex_ >= static_cast<int>(tilesetNames_.size())) {
          selectedTilesetIndex_ =
              tilesetNames_.empty()
                  ? 0
                  : static_cast<int>(tilesetNames_.size()) - 1;
        }

        const auto previewLabel =
            tilesetNames_.empty()
                ? std::string{}
                : getTilesetDisplayLabel(
                      static_cast<size_t>(selectedTilesetIndex_));
        ImGui::BeginDisabled(disableLocalSelector);
        if (!tilesetNames_.empty() &&
            ImGui::BeginCombo("##TilesetCombo", previewLabel.c_str())) {
          for (size_t i = 0; i < tilesetNames_.size(); ++i) {
            const bool isSelected =
                (selectedTilesetIndex_ == static_cast<int>(i));
            const auto label = getTilesetDisplayLabel(i);
            if (ImGui::Selectable(label.c_str(), isSelected)) {
              selectTileset(i);
            }
            if (isSelected) {
              ImGui::SetItemDefaultFocus();
            }
          }
          ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        if (disableLocalSelector && !tilesetNames_.empty()) {
          Utils::SetTooltipOnHover(kDisabledTilesetTooltip,
                                   ImGuiHoveredFlags_AllowWhenDisabled);
        }

        ImGui::Spacing();
        gridWidget_.renderControlsOnly(false);
        ImGui::Separator();
        ImGui::Spacing();
        gridWidget_.renderGridOnly();
      }
    }
  }
  ImGui::End();

  if (!windowOpen) {
    visible_ = false;
  }

  return true;
}

Domain::Tileset::Tileset *PaletteWindow::getTilesetAt(size_t index) const {
  if (!palette_) {
    return nullptr;
  }
  return palette_->getTilesetAt(index);
}

std::string PaletteWindow::getTilesetDisplayLabel(size_t index) const {
  if (index >= tilesetNames_.size()) {
    return {};
  }

  const auto &name = tilesetNames_[index];
  const auto duplicateCount = static_cast<int>(
      std::count(tilesetNames_.begin(), tilesetNames_.end(), name));
  if (duplicateCount <= 1) {
    return std::format("{}##tileset_{}", name, index);
  }

  const auto *tileset = getTilesetAt(index);
  const auto sourceStem =
      tileset && !tileset->getSourceFile().empty()
          ? tileset->getSourceFile().stem().string()
          : std::format("{}", index);
  return std::format("{} [{}]##tileset_{}", name, sourceStem, index);
}

std::optional<size_t>
PaletteWindow::findTilesetIndexForBrush(const Brushes::IBrush *brush) const {
  if (!brush || !palette_) {
    return std::nullopt;
  }

  const auto &tilesets = palette_->getTilesets();
  for (size_t i = 0; i < tilesets.size(); ++i) {
    const auto *tileset = tilesets[i];
    if (!tileset) {
      continue;
    }

    for (const auto &entry : tileset->getEntries()) {
      if (Domain::Tileset::isBrush(entry) &&
          Domain::Tileset::getBrush(entry) == brush) {
        return i;
      }
    }
  }

  return std::nullopt;
}

void PaletteWindow::syncActiveBrushSelection() {
  if (!brushController_) {
    return;
  }
  const auto *activeBrush = brushController_->getCurrentBrush();
  if (activeBrush == syncedActiveBrush_) {
    return;
  }
  syncedActiveBrush_ = activeBrush;
  if (!activeBrush || gridWidget_.isGlobalFilterActive()) {
    return;
  }

  if (const auto index = findTilesetIndexForBrush(activeBrush)) {
    selectTileset(*index);
  }
  gridWidget_.selectBrush(activeBrush, false, false);
}

} // namespace MapEditor::UI
