#include "TilesetGridWidget.h"

#include "UI/Core/Theme.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <limits>
#include <string_view>

#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <imgui.h>
#include <spdlog/spdlog.h>

#include "../../Brushes/BrushController.h"
#include "../../Brushes/Core/IBrush.h"
#include "../../Brushes/Types/RawBrush.h"
#include "../../Rendering/Core/Texture.h"
#include "../../Services/AppSettings.h"
#include "../../Services/ClientDataService.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "../../Domain/Tileset/Tileset.h"
#include "../../Domain/Tileset/TilesetEntry.h"
#include "../Utils/BrushPreviewRenderer.h"
#include "../Utils/BrushPreviewResolver.h"
#include "../Utils/UIUtils.hpp"

namespace MapEditor::UI {

const char *brushTypeLabel(Brushes::BrushType type);

void TilesetGridWidget::renderBrushGrid() {
  if (!tilesetRegistry_) {
    ImGui::TextDisabled(ICON_FA_TRIANGLE_EXCLAMATION
                        " Registry not initialized");
    return;
  }
  auto *tileset = currentTileset_;
  if (!tileset) {
    ImGui::TextDisabled(ICON_FA_TRIANGLE_EXCLAMATION " Tileset not found");
    return;
  }

  if (tileset->getEntries().empty()) {
    ImGui::TextDisabled(ICON_FA_BOX_OPEN " No brushes in this tileset");
    return;
  }

  syncActiveBrushSelection();

  ImGui::BeginChild("BrushGrid", ImVec2(0, 0), true);

  if (filterDirty_) {
    applyFilter();
    filterDirty_ = false;
  }

  bool showingCrossResults = !crossFilteredBrushes_.empty();

  if (filteredEntries_.empty() && crossFilteredBrushes_.empty() &&
      !std::string_view(filterBuffer_).empty()) {
    ImGui::TextDisabled(ICON_FA_FILTER_CIRCLE_XMARK " No brushes match filter");
    ImGui::EndChild();
    return;
  }

  float availableWidth = ImGui::GetContentRegionAvail().x;
  float itemSpacingX = ImGui::GetStyle().ItemSpacing.x;
  float actualItemWidth = getIconSize() + itemSpacingX;
  int columns =
      std::max(1, static_cast<int>(std::floor((availableWidth + itemSpacingX) /
                                              actualItemWidth)));

  // Process pending brush selection (find by name and select)
  if (pendingSelectBrush_ || !pendingSelectBrushName_.empty()) {
    selectedIndices_.clear();
    bool found = false;

    // Search in filtered entries
    for (size_t i = 0; i < filteredEntries_.size() && !found; ++i) {
      if (isBrush(filteredEntries_[i].entry)) {
        const auto *brush = getBrush(filteredEntries_[i].entry);
        const bool pointerMatch =
            pendingSelectBrush_ != nullptr && brush == pendingSelectBrush_;
        const bool nameMatch =
            pendingSelectBrush_ == nullptr && brush != nullptr &&
            brush->getName() == pendingSelectBrushName_;
        if (brush && (pointerMatch || nameMatch)) {
          selectedIndices_.insert(static_cast<int>(i));
          selectedBrush_ = brush;
          found = true;
        }
      }
    }
    pendingSelectBrush_ = nullptr;
    pendingSelectBrushName_.clear();
  }

  if (showingCrossResults) {
    // Cross-tileset search results
    int col = 0;
    for (size_t i = 0; i < crossFilteredBrushes_.size(); ++i) {
      const auto &bws = crossFilteredBrushes_[i];
      const auto *brush = bws.brush;

      if (col > 0) {
        ImGui::SameLine();
      }

      ImGui::PushID(static_cast<int>(i));

      ImVec2 tileSize(getIconSize(), getIconSize());
      ImVec2 cursorPos = ImGui::GetCursorScreenPos();

      const auto preview = getBrushPreview(brush);

      ImGui::InvisibleButton("##tile", tileSize);
      bool isHovered = ImGui::IsItemHovered();
      bool isClicked = ImGui::IsItemClicked();

      ImDrawList *dl = ImGui::GetWindowDrawList();

      const bool isSelected =
          selectedBrush_ == brush ||
          (brushController_ && brushController_->getCurrentBrush() == brush);

      auto [isPulsing, pulseElapsed] = computePulseState(brush);

      renderBrushCard(cursorPos, tileSize, preview, isSelected, isHovered,
                      isPulsing, pulseElapsed, brush->getType());

      // Tooltip
      if (isHovered) {
        ImGui::BeginTooltip();
        const char *label = brushTypeLabel(brush->getType());
        if (label)
          ImGui::Text("%s: %s", label, brush->getName().c_str());
        else
          ImGui::Text("%s", brush->getName().c_str());
        ImGui::TextDisabled("From: %s", bws.sourceTileset.c_str());
        ImGui::TextDisabled("Double-click to jump");
        ImGui::EndTooltip();
      }

      if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
        if (onBrushDoubleClicked_) {
          onBrushDoubleClicked_(bws.sourceTileset, brush->getName());
        }
      }

      // Click handling
      if (isClicked) {
        selectedBrush_ = brush;
        if (brushController_) {
          brushController_->setBrush(const_cast<Brushes::IBrush *>(brush));
        }
        if (onBrushSelected_) {
          auto *rawBrush = dynamic_cast<const Brushes::RawBrush *>(brush);
          onBrushSelected_(rawBrush ? rawBrush->getItemId() : 0,
                           brush->getName());
        }
      }

      ImGui::PopID();

      col++;
      if (col >= columns) {
        col = 0;
      }
    }
  } else {
    // Single tileset entries
    int col = 0;
    for (size_t entryIdx = 0; entryIdx < filteredEntries_.size(); ++entryIdx) {
      const auto &fe = filteredEntries_[entryIdx];

      if (isSeparator(fe.entry)) {
        // Separator - render on new row
        if (col > 0) {
          col = 0;
        }

        const auto &sep = getSeparator(fe.entry);
        bool isCollapsed = collapsedSections_[fe.originalIndex];

        ImGui::PushID(static_cast<int>(fe.originalIndex + 10000));

        // Collapsible header style
        ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.2f, 0.2f, 0.3f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered,
                              ImVec4(0.3f, 0.3f, 0.4f, 1.0f));

        std::string headerLabel = sep.name.empty() ? "---" : sep.name;
        if (ImGui::CollapsingHeader(headerLabel.c_str(),
                                    ImGuiTreeNodeFlags_DefaultOpen)) {
          collapsedSections_[fe.originalIndex] = false;
        } else {
          collapsedSections_[fe.originalIndex] = true;
        }

        ImGui::PopStyleColor(2);
        ImGui::PopID();
        continue;
      }

      // Check if section is collapsed
      // Find previous separator
      bool inCollapsedSection = false;
      for (int j = static_cast<int>(entryIdx) - 1; j >= 0; --j) {
        if (isSeparator(filteredEntries_[j].entry)) {
          inCollapsedSection =
              collapsedSections_[filteredEntries_[j].originalIndex];
          break;
        }
      }

      if (inCollapsedSection) {
        continue;
      }

      const auto *brush = getBrush(fe.entry);
      if (!brush)
        continue;

      if (col > 0) {
        ImGui::SameLine();
      }

      ImGui::PushID(static_cast<int>(fe.originalIndex));

      ImVec2 tileSize(getIconSize(), getIconSize());
      ImVec2 cursorPos = ImGui::GetCursorScreenPos();

      const auto preview = getBrushPreview(brush);

      // Drag source
      ImGui::InvisibleButton("##tile", tileSize);
      bool isHovered = ImGui::IsItemHovered();
      bool isClicked = ImGui::IsItemClicked();
      bool isSelected = selectedIndices_.count(static_cast<int>(entryIdx)) > 0 ||
                        selectedBrush_ == brush ||
                        (brushController_ &&
                         brushController_->getCurrentBrush() == brush);

      // Scroll to this brush if it's the target
      if ((scrollToBrush_ && brush == scrollToBrush_) ||
          (!scrollToBrush_ && !scrollToBrushName_.empty() &&
           brush->getName() == scrollToBrushName_)) {
        ImGui::SetScrollHereY(0.5f);
        scrollToBrush_ = nullptr;
        scrollToBrushName_.clear();
      }

      // Drag-drop source
      if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
        ImGui::SetDragDropPayload("TILESET_ENTRY", &fe.originalIndex,
                                  sizeof(size_t));
        ImGui::Text("Moving: %s", brush->getName().c_str());
        ImGui::EndDragDropSource();
      }

      // Drag-drop target
      if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload *payload =
                ImGui::AcceptDragDropPayload("TILESET_ENTRY")) {
          size_t sourceIdx = *static_cast<const size_t *>(payload->Data);
          if (sourceIdx != fe.originalIndex && currentTileset_) {
            // Perform move
            currentTileset_->moveEntry(sourceIdx, fe.originalIndex);
            filterDirty_ = true;
            if (onTilesetModified_) {
              onTilesetModified_(*currentTileset_);
            }
          }
        }
        ImGui::EndDragDropTarget();
      }

      ImDrawList *dl = ImGui::GetWindowDrawList();

      // Render card with pulse animation support
      auto [isPulsing, pulseElapsed] = computePulseState(brush);
      renderBrushCard(cursorPos, tileSize, preview, isSelected, isHovered,
                      isPulsing, pulseElapsed, brush->getType());

      // Tooltip
      if (isHovered) {
        ImGui::BeginTooltip();
        const char *label = brushTypeLabel(brush->getType());
        if (label)
          ImGui::Text("%s: %s", label, brush->getName().c_str());
        else
          ImGui::Text("%s", brush->getName().c_str());
        ImGui::EndTooltip();
      }

      // Click handling
      if (isClicked) {
        bool ctrlHeld = ImGui::GetIO().KeyCtrl;
        bool shiftHeld = ImGui::GetIO().KeyShift;

        if (ctrlHeld) {
          // Toggle selection
          if (isSelected) {
            selectedIndices_.erase(static_cast<int>(entryIdx));
          } else {
            selectedIndices_.insert(static_cast<int>(entryIdx));
          }
        } else if (shiftHeld && lastClickedIndex_ >= 0) {
          // Range select
          int start = std::min(lastClickedIndex_, static_cast<int>(entryIdx));
          int end = std::max(lastClickedIndex_, static_cast<int>(entryIdx));
          for (int k = start; k <= end; ++k) {
            selectedIndices_.insert(k);
          }
        } else {
          // Single select
          selectedIndices_.clear();
          selectedIndices_.insert(static_cast<int>(entryIdx));

          selectedBrush_ = brush;
          if (brushController_) {
            brushController_->setBrush(const_cast<Brushes::IBrush *>(brush));
          }
          if (onBrushSelected_) {
            auto *rawBrush = dynamic_cast<const Brushes::RawBrush *>(brush);
            onBrushSelected_(rawBrush ? rawBrush->getItemId() : 0,
                             brush->getName());
          }
        }
        lastClickedIndex_ = static_cast<int>(entryIdx);
      }

      ImGui::PopID();

      col++;
      if (col >= columns) {
        col = 0;
      }
    }
  }

  ImGui::EndChild();
}

} // namespace MapEditor::UI
