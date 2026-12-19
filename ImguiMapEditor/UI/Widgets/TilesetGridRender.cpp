#include "TilesetGridWidget.h"

#include "UI/Core/Theme.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string_view>

#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <imgui.h>

#include "../../Brushes/BrushController.h"
#include "../../Brushes/Core/IBrush.h"
#include "../../Brushes/Types/RawBrush.h"
#include "../../Domain/Tileset/Tileset.h"
#include "../../Domain/Tileset/TilesetEntry.h"
#include "../../Rendering/Core/Texture.h"
#include "../../Services/AppSettings.h"
#include "../../Services/ClientDataService.h"
#include "../Utils/BrushPreviewResolver.h"
#include "Rendering/Sprites/SpriteManager.h"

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
  uiAnimElapsedMs_ = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now().time_since_epoch())
                         .count();

  ImGui::BeginChild("BrushGrid", ImVec2(0, 0), true);

  if (filterDirty_) {
    applyFilter();
    filterDirty_ = false;
  }

  const bool showingCrossResults = !crossFilteredBrushes_.empty();
  if (filteredEntries_.empty() && crossFilteredBrushes_.empty() &&
      !std::string_view(filterBuffer_).empty()) {
    ImGui::TextDisabled(ICON_FA_FILTER_CIRCLE_XMARK " No brushes match filter");
    ImGui::EndChild();
    return;
  }

  const ImGuiStyle &style = ImGui::GetStyle();
  const float iconSize = getIconSize();
  const float availableWidth = ImGui::GetContentRegionAvail().x;
  const float itemSpacingX = style.ItemSpacing.x;
  const float rowHeight = iconSize + style.ItemSpacing.y;
  const int columns = std::max(
      1, static_cast<int>(std::floor((availableWidth + itemSpacingX) /
                                     (iconSize + itemSpacingX))));

  if (pendingSelectBrush_ || !pendingSelectBrushName_.empty()) {
    selectedIndices_.clear();
    bool found = false;
    for (size_t i = 0; i < filteredEntries_.size() && !found; ++i) {
      if (isBrush(filteredEntries_[i].entry)) {
        const auto *brush = getBrush(filteredEntries_[i].entry);
        const bool pointerMatch =
            pendingSelectBrush_ != nullptr && brush == pendingSelectBrush_;
        const bool nameMatch = pendingSelectBrush_ == nullptr &&
                               brush != nullptr &&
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

  const Brushes::IBrush *hoveredThisFrame = nullptr;

  if (showingCrossResults) {
    const int totalItems = static_cast<int>(crossFilteredBrushes_.size());
    const int totalRows = (totalItems + columns - 1) / columns;
    ImGuiListClipper clipper;
    clipper.Begin(totalRows, rowHeight);
    while (clipper.Step()) {
      for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
        const int start = row * columns;
        const int end = std::min(start + columns, totalItems);
        for (int i = start; i < end; ++i) {
          if (i > start) {
            ImGui::SameLine();
          }
          const auto &bws = crossFilteredBrushes_[static_cast<size_t>(i)];
          const auto *brush = bws.brush;
          ImGui::PushID(i);

          const ImVec2 tileSize(iconSize, iconSize);
          const ImVec2 cursorPos = ImGui::GetCursorScreenPos();
          const bool wasHovered = (brush == lastHoveredBrush_);
          const auto preview = getBrushPreview(brush, wasHovered);

          ImGui::InvisibleButton("##tile", tileSize);
          const bool isHovered = ImGui::IsItemHovered();
          const bool isClicked = ImGui::IsItemClicked();
          if (isHovered) {
            hoveredThisFrame = brush;
          }

          const bool isSelected =
              selectedBrush_ == brush ||
              (brushController_ && brushController_->getCurrentBrush() == brush);
          auto [isPulsing, pulseElapsed] = computePulseState(brush);
          renderBrushCard(cursorPos, tileSize, preview, isSelected, isHovered,
                          isPulsing, pulseElapsed, brush->getType());

          if (isHovered) {
            ImGui::BeginTooltip();
            if (const char *label = brushTypeLabel(brush->getType())) {
              ImGui::Text("%s: %s", label, brush->getName().c_str());
            } else {
              ImGui::TextUnformatted(brush->getName().c_str());
            }
            ImGui::TextDisabled("From: %s", bws.sourceTileset.c_str());
            ImGui::TextDisabled("Double-click to jump");
            ImGui::EndTooltip();
          }
          if (isHovered && ImGui::IsMouseDoubleClicked(0) &&
              onBrushDoubleClicked_) {
            onBrushDoubleClicked_(bws.sourceTileset, brush->getName());
          }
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
        }
      }
    }
  } else {
    // Render contiguous brush runs using row-based ImGuiListClipper
    size_t entryIdx = 0;
    while (entryIdx < filteredEntries_.size()) {
      const auto &fe = filteredEntries_[entryIdx];
      if (isSeparator(fe.entry)) {
        const auto &sep = getSeparator(fe.entry);
        ImGui::PushID(static_cast<int>(fe.originalIndex + 10000));
        ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.2f, 0.2f, 0.3f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered,
                              ImVec4(0.3f, 0.3f, 0.4f, 1.0f));
        const std::string headerLabel = sep.name.empty() ? "---" : sep.name;
        const bool open = ImGui::CollapsingHeader(
            headerLabel.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
        collapsedSections_[fe.originalIndex] = !open;
        ImGui::PopStyleColor(2);
        ImGui::PopID();

        ++entryIdx;
        if (!open) {
          while (entryIdx < filteredEntries_.size() &&
                 !isSeparator(filteredEntries_[entryIdx].entry)) {
            ++entryIdx;
          }
        }
        continue;
      }

      const size_t runStart = entryIdx;
      while (entryIdx < filteredEntries_.size() &&
             !isSeparator(filteredEntries_[entryIdx].entry)) {
        ++entryIdx;
      }
      const size_t runCount = entryIdx - runStart;
      if (runCount == 0) {
        continue;
      }

      // Collect valid brush entries in run & handle scrollToBrush before clipping
      std::vector<size_t> runEntries;
      runEntries.reserve(runCount);
      int scrollTargetRow = -1;
      for (size_t k = runStart; k < entryIdx; ++k) {
        if (const auto *b = getBrush(filteredEntries_[k].entry)) {
          if ((scrollToBrush_ && b == scrollToBrush_) ||
              (!scrollToBrush_ && !scrollToBrushName_.empty() &&
               b->getName() == scrollToBrushName_)) {
            scrollTargetRow = static_cast<int>(runEntries.size()) / columns;
          }
          runEntries.push_back(k);
        }
      }
      if (runEntries.empty()) {
        continue;
      }

      const float runTopY = ImGui::GetCursorPosY();
      if (scrollTargetRow >= 0) {
        ImGui::SetScrollY(
            std::max(0.0f, runTopY + scrollTargetRow * rowHeight - rowHeight));
        scrollToBrush_ = nullptr;
        scrollToBrushName_.clear();
      }

      const int totalItems = static_cast<int>(runEntries.size());
      const int totalRows = (totalItems + columns - 1) / columns;
      ImGuiListClipper clipper;
      clipper.Begin(totalRows, rowHeight);
      while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
          const int rStart = row * columns;
          const int rEnd = std::min(rStart + columns, totalItems);
          for (int i = rStart; i < rEnd; ++i) {
            if (i > rStart) {
              ImGui::SameLine();
            }
            const size_t feIdx = runEntries[static_cast<size_t>(i)];
            const auto &itemFe = filteredEntries_[feIdx];
            const auto *brush = getBrush(itemFe.entry);
            ImGui::PushID(static_cast<int>(itemFe.originalIndex));

            const ImVec2 tileSize(iconSize, iconSize);
            const ImVec2 cursorPos = ImGui::GetCursorScreenPos();
            const bool wasHovered = (brush == lastHoveredBrush_);
            const auto preview = getBrushPreview(brush, wasHovered);

            ImGui::InvisibleButton("##tile", tileSize);
            const bool isHovered = ImGui::IsItemHovered();
            const bool isClicked = ImGui::IsItemClicked();
            if (isHovered) {
              hoveredThisFrame = brush;
            }
            const bool isSelected =
                selectedIndices_.count(static_cast<int>(feIdx)) > 0 ||
                selectedBrush_ == brush ||
                (brushController_ &&
                 brushController_->getCurrentBrush() == brush);

            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
              ImGui::SetDragDropPayload("TILESET_ENTRY", &itemFe.originalIndex,
                                        sizeof(size_t));
              ImGui::Text("Moving: %s", brush->getName().c_str());
              ImGui::EndDragDropSource();
            }
            if (ImGui::BeginDragDropTarget()) {
              if (const ImGuiPayload *payload =
                      ImGui::AcceptDragDropPayload("TILESET_ENTRY")) {
                const size_t sourceIdx =
                    *static_cast<const size_t *>(payload->Data);
                if (sourceIdx != itemFe.originalIndex && currentTileset_) {
                  currentTileset_->moveEntry(sourceIdx, itemFe.originalIndex);
                  filterDirty_ = true;
                  if (onTilesetModified_) {
                    onTilesetModified_(*currentTileset_);
                  }
                }
              }
              ImGui::EndDragDropTarget();
            }

            auto [isPulsing, pulseElapsed] = computePulseState(brush);
            renderBrushCard(cursorPos, tileSize, preview, isSelected, isHovered,
                            isPulsing, pulseElapsed, brush->getType());

            if (isHovered) {
              ImGui::BeginTooltip();
              if (const char *label = brushTypeLabel(brush->getType())) {
                ImGui::Text("%s: %s", label, brush->getName().c_str());
              } else {
                ImGui::TextUnformatted(brush->getName().c_str());
              }
              ImGui::EndTooltip();
            }

            if (isClicked) {
              const bool ctrlHeld = ImGui::GetIO().KeyCtrl;
              const bool shiftHeld = ImGui::GetIO().KeyShift;
              if (ctrlHeld) {
                if (isSelected) {
                  selectedIndices_.erase(static_cast<int>(feIdx));
                } else {
                  selectedIndices_.insert(static_cast<int>(feIdx));
                }
              } else if (shiftHeld && lastClickedIndex_ >= 0) {
                const int lo =
                    std::min(lastClickedIndex_, static_cast<int>(feIdx));
                const int hi =
                    std::max(lastClickedIndex_, static_cast<int>(feIdx));
                for (int k = lo; k <= hi; ++k) {
                  selectedIndices_.insert(k);
                }
              } else {
                selectedIndices_.clear();
                selectedIndices_.insert(static_cast<int>(feIdx));
                selectedBrush_ = brush;
                if (brushController_) {
                  brushController_->setBrush(
                      const_cast<Brushes::IBrush *>(brush));
                }
                if (onBrushSelected_) {
                  auto *rawBrush =
                      dynamic_cast<const Brushes::RawBrush *>(brush);
                  onBrushSelected_(rawBrush ? rawBrush->getItemId() : 0,
                                   brush->getName());
                }
              }
              lastClickedIndex_ = static_cast<int>(feIdx);
            }
            ImGui::PopID();
          }
        }
      }
    }
  }

  lastHoveredBrush_ = hoveredThisFrame;
  ImGui::EndChild();
}

} // namespace MapEditor::UI
