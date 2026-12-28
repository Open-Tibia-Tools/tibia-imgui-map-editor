#include "BrushSettingsPanel.h"

#include "Brushes/BrushController.h"
#include "IconsFontAwesome6.h"
#include "Services/BrushSettingsService.h"
#include "UI/Helpers/BrushToolOptionsModel.h"
#include "UI/Utils/IconTextureCache.h"
#include "UI/Utils/ImGuiTexture.h"
#include <format>
#include <imgui.h>
#include <string>

namespace MapEditor::UI::Panels {

namespace {

void pushActiveGreenIf(bool active) {
  if (active) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.6f, 0.2f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.3f, 0.7f, 0.3f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.1f, 0.5f, 0.1f, 1.0f));
  }
}

void popActiveGreenIf(bool active) {
  if (active) {
    ImGui::PopStyleColor(3);
  }
}

bool renderPresetIconButton(const char *id, const UI::IconTextureCache *cache,
                            const std::string &iconName,
                            const char *fallbackText, const ImVec2 &size,
                            bool active, const char *tooltip) {
  ImGui::PushID(id);
  pushActiveGreenIf(active);
  bool clicked = false;
  const auto info = cache ? cache->getIcon(iconName) : UI::IconTextureCache::IconInfo{};
  if (info.texture.isValid()) {
    const float pad = 2.0f;
    const ImVec2 imgSize(size.x - pad * 2.0f, size.y - pad * 2.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(pad, pad));
    clicked =
        ImGui::ImageButton("##icon", UI::toImTextureId(info.texture), imgSize);
    ImGui::PopStyleVar();
  } else {
    clicked = ImGui::Button(fallbackText, size);
  }
  popActiveGreenIf(active);
  if (tooltip) {
    ImGui::SetItemTooltip("%s", tooltip);
  }
  ImGui::PopID();
  return clicked;
}

} // namespace

void BrushSettingsPanel::renderSize() {
  if (!controller_ || !service_) {
    return;
  }
  const auto *activeBrush = controller_->getCurrentBrush();
  if (!BrushToolOptionsModel::hasBrushSizeControls(activeBrush)) {
    return;
  }

  if (!ImGui::CollapsingHeader("Size", ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  const float frameH = ImGui::GetFrameHeight();
  const ImVec2 iconBtnSize(frameH, frameH);
  const auto shape = service_->getBrushShape();
  const bool exact = service_->isExactBrushSize();
  const int activePreset = service_->getStandardSize();
  int sizeX = service_->getBrushSizeX();
  int sizeY = service_->getBrushSizeY();

  // Shape toggle row (Square / Circle)
  if (renderPresetIconButton("shape_square", iconCache_, "rectangular_4",
                             ICON_FA_SQUARE, iconBtnSize,
                             shape == Services::BrushShape::Square,
                             "Square brush shape")) {
    service_->setBrushShape(Services::BrushShape::Square);
  }
  ImGui::SameLine();
  if (renderPresetIconButton("shape_circle", iconCache_, "circular_4",
                             ICON_FA_CIRCLE, iconBtnSize,
                             shape == Services::BrushShape::Circle,
                             "Circular brush shape")) {
    service_->setBrushShape(Services::BrushShape::Circle);
  }

  // 7 legacy size preset buttons ({0, 1, 2, 4, 6, 8, 11})
  const auto presets = Services::BrushSettingsService::getStandardSizeProgression();
  const char *prefix =
      (shape == Services::BrushShape::Circle) ? "circular_" : "rectangular_";
  for (size_t i = 0; i < presets.size(); ++i) {
    if (i > 0) {
      ImGui::SameLine();
    }
    const int preset = presets[i];
    const std::string id = std::format("preset_{}", i);
    const std::string iconName = std::format("{}{}", prefix, i + 1);
    const std::string fallback = std::to_string(i + 1);
    const std::string tip = std::format("Size preset {} (radius {})", i + 1, preset);
    const bool isActive = !exact && (activePreset == preset);
    if (renderPresetIconButton(id.c_str(), iconCache_, iconName,
                               fallback.c_str(), iconBtnSize, isActive,
                               tip.c_str())) {
      service_->setExactBrushSize(false);
      service_->setStandardSize(preset);
      sizeX = service_->getBrushSizeX();
      sizeY = service_->getBrushSizeY();
    }
  }

  // Row X
  ImGui::PushID("exact_toggle");
  pushActiveGreenIf(exact);
  if (ImGui::Button(ICON_FA_BULLSEYE, iconBtnSize)) {
    service_->setExactBrushSize(!exact);
  }
  popActiveGreenIf(exact);
  ImGui::SetItemTooltip("Toggle exact size (bullseye)");
  ImGui::PopID();

  ImGui::SameLine();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("X");
  ImGui::SameLine();

  const int minVal = exact ? 1 : 0;
  const int maxVal = Services::BrushSettingsService::maxAxisSize(exact);
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 40.0f);
  if (ImGui::SliderInt("##SizeX", &sizeX, minVal, maxVal)) {
    service_->setBrushSizeX(sizeX);
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Brush axis size (Ctrl+Click to enter an exact number)");
  }
  ImGui::SameLine();
  ImGui::Text("%d", service_->getEffectiveAxisSpanX());

  // Row Y
  const bool aspectLocked = service_->isBrushAspectRatioLocked();
  ImGui::PushID("aspect_toggle");
  pushActiveGreenIf(aspectLocked);
  if (ImGui::Button(aspectLocked ? ICON_FA_LINK : ICON_FA_LINK_SLASH,
                    iconBtnSize)) {
    service_->setBrushAspectRatioLocked(!aspectLocked);
  }
  popActiveGreenIf(aspectLocked);
  ImGui::SetItemTooltip("Toggle aspect ratio lock");
  ImGui::PopID();

  ImGui::SameLine();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Y");
  ImGui::SameLine();

  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 40.0f);
  if (ImGui::SliderInt("##SizeY", &sizeY, minVal, maxVal)) {
    service_->setBrushSizeY(sizeY);
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Brush axis size (Ctrl+Click to enter an exact number)");
  }
  ImGui::SameLine();
  ImGui::Text("%d", service_->getEffectiveAxisSpanY());
}

} // namespace MapEditor::UI::Panels
