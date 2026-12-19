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
#include "../Utils/PreviewUtils.h"
#include "../Utils/UIUtils.h"
#include "Core/UiAnimationMode.h"

namespace MapEditor::UI {

using namespace Domain::Tileset;
using Brushes::BrushType;

namespace {

ImU32 brushTypeColor(BrushType type) {
  switch (type) {
  case BrushType::Ground:
    return IM_COL32(80, 220, 80, 255);
  case BrushType::Wall:
    return IM_COL32(180, 180, 220, 255);
  case BrushType::WallDecoration:
    return IM_COL32(100, 160, 255, 255);
  case BrushType::Door:
    return IM_COL32(255, 180, 60, 255);
  case BrushType::Doodad:
    return IM_COL32(255, 230, 50, 255);
  case BrushType::Table:
    return IM_COL32(200, 130, 60, 255);
  case BrushType::Carpet:
    return IM_COL32(200, 80, 220, 255);
  default:
    return 0;
  }
}

} // namespace

const char *brushTypeLabel(BrushType type) {
  switch (type) {
  case BrushType::Ground:
    return "Ground";
  case BrushType::Wall:
    return "Wall";
  case BrushType::WallDecoration:
    return "Wall Deco";
  case BrushType::Door:
    return "Door";
  case BrushType::Doodad:
    return "Doodad";
  case BrushType::Table:
    return "Table";
  case BrushType::Carpet:
    return "Carpet";
  default:
    return nullptr;
  }
}

TilesetGridWidget::TilesetGridWidget() = default;

TilesetGridWidget::~TilesetGridWidget() = default;

void TilesetGridWidget::initialize(
    Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager,
    Brushes::BrushController *brushController,
    Domain::Tileset::TilesetRegistry &tilesetRegistry,
    Services::AppSettings *appSettings) {
  clientData_ = clientData;
  spriteManager_ = spriteManager;
  brushController_ = brushController;
  tilesetRegistry_ = &tilesetRegistry;
  appSettings_ = appSettings;
}

float TilesetGridWidget::getIconSize() const {
  if (appSettings_) {
    return appSettings_->paletteIconSize;
  }
  return iconSizeFallback_;
}

void TilesetGridWidget::setTileset(Domain::Tileset::Tileset *tileset) {
  if (currentTileset_ != tileset) {
    currentTileset_ = tileset;
    tilesetName_ = tileset ? tileset->getName() : std::string{};
    filterDirty_ = true;
  }
}

Utils::ResolvedBrushPreview
TilesetGridWidget::getBrushPreview(const Brushes::IBrush *brush,
                                   bool isHovered) const {
  bool animate = false;
  if (appSettings_) {
    switch (appSettings_->uiAnimationMode) {
    case UiAnimationMode::Off:
      animate = false;
      break;
    case UiAnimationMode::OnHover:
      animate = isHovered;
      break;
    case UiAnimationMode::Always:
      animate = true;
      break;
    }
  } else {
    animate = isHovered;
  }
  return Utils::ResolveBrushPreview(brush, clientData_, spriteManager_,
                                    animate, animate ? uiAnimElapsedMs_ : 0);
}

std::pair<bool, float> TilesetGridWidget::computePulseState(const Brushes::IBrush *brush) {
  bool isPulsing = pulseBrush_ && brush == pulseBrush_;
  if (!isPulsing && !pulseBrushName_.empty()) {
    isPulsing = brush->getName() == pulseBrushName_;
  }
  if (!isPulsing) return {false, 0.0f};

  float currentTime = static_cast<float>(ImGui::GetTime());
  if (pulseStartTime_ < 0) pulseStartTime_ = currentTime;
  float elapsed = currentTime - pulseStartTime_;
  if (elapsed >= PULSE_DURATION) {
    pulseBrush_ = nullptr;
    pulseBrushName_.clear();
    pulseStartTime_ = -1.0f;
    return {false, 0.0f};
  }
  return {true, elapsed};
}

void TilesetGridWidget::syncActiveBrushSelection() {
  if (!brushController_) {
    return;
  }
  const auto *activeBrush = brushController_->getCurrentBrush();
  if (activeBrush == syncedActiveBrush_) {
    return;
  }
  syncedActiveBrush_ = activeBrush;
  if (!activeBrush) {
    selectedBrush_ = nullptr;
    selectedIndices_.clear();
    return;
  }

  selectedBrush_ = activeBrush;
  selectBrush(activeBrush, false, false);

  if (std::string_view filterValue{filterBuffer_}; !filterValue.empty()) {
    const auto matchesFilter =
        std::search(activeBrush->getName().begin(), activeBrush->getName().end(),
                    filterValue.begin(), filterValue.end(),
                    [](unsigned char lhs, unsigned char rhs) {
                      return std::tolower(lhs) == std::tolower(rhs);
                    }) != activeBrush->getName().end();
    if (!matchesFilter) {
      clearFilter();
    }
  }
}

void TilesetGridWidget::renderBrushCard(ImVec2 cursorPos, ImVec2 size,
                                         const Utils::ResolvedBrushPreview &preview,
                                         bool isSelected, bool isHovered,
                                         bool isPulsing, float pulseElapsed,
                                         BrushType brushType) {
  ImDrawList *dl = ImGui::GetWindowDrawList();
  constexpr float CARD_ROUNDING = 4.0f;
  constexpr float IMG_ROUNDING = 3.0f;
  constexpr float IMG_PADDING = 2.0f;
  ImVec2 rectMax(cursorPos.x + size.x, cursorPos.y + size.y);

  // Rounded card background using ImGui theme colors
  ImU32 bgCol = ImGui::GetColorU32(ImGuiCol_FrameBg);
  ImU32 borderCol = ImGui::GetColorU32(ImGuiCol_Border);
  if (isSelected) {
    bgCol = ImGui::GetColorU32(ImGuiCol_Header);
  } else if (isHovered) {
    bgCol = ImGui::GetColorU32(ImGuiCol_HeaderHovered);
  } else if (ImU32 typeCol = brushTypeColor(brushType); typeCol != 0) {
    borderCol = typeCol;
  }
  dl->AddRectFilled(cursorPos, rectMax, bgCol, CARD_ROUNDING);
  dl->AddRect(cursorPos, rectMax, borderCol, CARD_ROUNDING);

  // Rounded image inside card with padding (aspect-ratio preserved)
  if (preview.texture && preview.texture->isValid()) {
    ImVec2 imgMin(cursorPos.x + IMG_PADDING, cursorPos.y + IMG_PADDING);
    ImVec2 imgMax(rectMax.x - IMG_PADDING, rectMax.y - IMG_PADDING);
    const Utils::FittedRect fit = Utils::FitSpriteInSlot(
        imgMin, imgMax, static_cast<float>(preview.texture->getWidth()),
        static_cast<float>(preview.texture->getHeight()));
    dl->AddImageRounded(
        reinterpret_cast<void *>(static_cast<uintptr_t>(preview.texture->id())),
        ImVec2(fit.min_x, fit.min_y), ImVec2(fit.max_x, fit.max_y),
        ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, IMG_ROUNDING);
  } else if (!preview.fallbackLabel.empty()) {
    // Fallback text label - truncate to fit within card
    std::string label = preview.fallbackLabel;
    const float maxTextWidth = std::max(16.0f, size.x - 8.0f);
    ImVec2 textSize = ImGui::CalcTextSize(label.c_str());
    if (textSize.x > maxTextWidth && !label.empty()) {
      // Estimate truncation length to minimize CalcTextSize calls
      float avgCharWidth = textSize.x / static_cast<float>(label.size());
      size_t estimated = static_cast<size_t>(maxTextWidth / avgCharWidth);
      if (estimated > 3) {
        label = label.substr(0, estimated - 3);
      } else {
        label = label.substr(0, 1);
      }
      while (label.size() > 1 && ImGui::CalcTextSize((label + "...").c_str()).x > maxTextWidth) {
        label.pop_back();
      }
      label += "...";
      textSize = ImGui::CalcTextSize(label.c_str());
    }
    ImVec2 textPos{cursorPos.x + (size.x - textSize.x) * 0.5f,
                   cursorPos.y + (size.y - textSize.y) * 0.5f};
    dl->AddText(textPos, IM_COL32(220, 220, 220, 255), label.c_str());
  }

  // Selection / pulse border
  if (isSelected) {
    if (isPulsing && pulseElapsed < PULSE_DURATION) {
      float pulse = 0.5f + 0.5f * std::sin(pulseElapsed * 8.0f);
      ImU32 pulseCol = IM_COL32(static_cast<int>(50 * (1 - pulse)),
                                 static_cast<int>(220 * pulse + 35),
                                 static_cast<int>(80 * pulse), 255);
      float thickness = 2.0f + pulse * 2.0f;
      dl->AddRect(cursorPos, rectMax, pulseCol, CARD_ROUNDING, 0, thickness);
    } else {
      dl->AddRect(cursorPos, rectMax, IM_COL32(100, 180, 255, 255), CARD_ROUNDING,
                  0, 2.0f);
    }
  }
}

void TilesetGridWidget::render() {
  if (tilesetName_.empty()) {
    ImGui::TextDisabled(ICON_FA_BOX_OPEN " No tileset selected");
    return;
  }

  renderFilterInput();
  ImGui::Separator();
  renderBrushGrid();
}

void TilesetGridWidget::renderControlsOnly(bool /*vertical*/) {
  // Note: vertical parameter currently unused, kept for potential future layout
  // differences
  ImGui::SetNextItemWidth(-1);
  if (ImGui::InputTextWithHint("##Filter", ICON_FA_FILTER " Filter...",
                               filterBuffer_, sizeof(filterBuffer_))) {
    filterDirty_ = true;
  }
  Utils::SetTooltipOnHover("Filter brushes by name");

  if (!std::string_view(filterBuffer_).empty()) {
    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_XMARK "##ClearFilter")) {
      filterBuffer_[0] = '\0';
      filterDirty_ = true;
    }
    Utils::SetTooltipOnHover("Clear filter");
  }
}

void TilesetGridWidget::renderGridOnly() {
  if (tilesetName_.empty()) {
    ImGui::TextDisabled(ICON_FA_BOX_OPEN " No tileset selected");
    return;
  }

  renderBrushGrid();
}

void TilesetGridWidget::renderFilterInput() {
  float availableWidth = ImGui::GetContentRegionAvail().x;
  ImGui::SetNextItemWidth(availableWidth - 130.0f);
  if (ImGui::InputTextWithHint("##Filter", ICON_FA_FILTER " Filter...",
                               filterBuffer_, sizeof(filterBuffer_))) {
    filterDirty_ = true;
  }
  Utils::SetTooltipOnHover("Filter brushes by name");

  if (!std::string_view(filterBuffer_).empty()) {
    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_XMARK "##ClearFilter")) {
      filterBuffer_[0] = '\0';
      filterDirty_ = true;
    }
    Utils::SetTooltipOnHover("Clear filter");
  }
}

void TilesetGridWidget::applyFilter() {
  if (!tilesetRegistry_) {
    filteredEntries_.clear();
    return;
  }
  auto *tileset = currentTileset_;
  if (!tileset) {
    filteredEntries_.clear();
    return;
  }

  const auto &entries = tileset->getEntries();

  std::string lowerFilter = filterBuffer_;
  std::transform(lowerFilter.begin(), lowerFilter.end(), lowerFilter.begin(),
                 [](unsigned char c) { return std::tolower(c); });

  bool useCrossSearch = !lowerFilter.empty() && !allBrushes_.empty();

  if (useCrossSearch) {
    crossFilteredBrushes_.clear();
    crossFilteredBrushes_.reserve(allBrushes_.size());
    filteredEntries_.clear();

    std::copy_if(allBrushes_.begin(), allBrushes_.end(),
                 std::back_inserter(crossFilteredBrushes_),
                 [&](const BrushWithSource &entry) {
                   const auto &brushName = entry.brush->getName();
                   return std::search(brushName.begin(), brushName.end(),
                                      lowerFilter.begin(), lowerFilter.end(),
                                      [](unsigned char c1, unsigned char c2) {
                                        return std::tolower(c1) == c2;
                                      }) != brushName.end();
                 });
  } else {
    crossFilteredBrushes_.clear();
    filteredEntries_.clear();
    filteredEntries_.reserve(entries.size());

    for (size_t i = 0; i < entries.size(); ++i) {
      const auto &entry = entries[i];

      if (isSeparator(entry)) {
        if (lowerFilter.empty()) {
          filteredEntries_.push_back({i, entry});
        }
      } else if (isBrush(entry)) {
        const auto *brush = getBrush(entry);
        if (brush) {
          if (lowerFilter.empty()) {
            filteredEntries_.push_back({i, entry});
          } else {
            const auto &brushName = brush->getName();
            bool matches = std::search(brushName.begin(), brushName.end(),
                                       lowerFilter.begin(), lowerFilter.end(),
                                       [](unsigned char c1, unsigned char c2) {
                                         return std::tolower(c1) == c2;
                                       }) != brushName.end();
            if (matches) {
              filteredEntries_.push_back({i, entry});
            }
          }
        }
      }
    }
  }
}

} // namespace MapEditor::UI
