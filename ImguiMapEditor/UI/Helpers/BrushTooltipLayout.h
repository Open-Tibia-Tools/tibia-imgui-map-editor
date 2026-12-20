#pragma once

#include "UI/Helpers/BrushTooltipModel.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::UI {

// Pure ImGui-free geometry calculator for brush & item tooltip cards
// (1:1 REDUX-WX ComputeCardLayout parity). Zero ImGui or OpenGL dependencies
// so headless CTest targets can verify layout invariants directly.

enum class TooltipTextRole : uint8_t {
  Title = 0,
  Subtitle,
  SectionTitle,
  Body,
  Tag,
  Count,
};

struct TooltipTextMetrics {
  float titleLineHeight = 15.0f;
  float smallLineHeight = 13.0f;

  [[nodiscard]] constexpr float
  lineHeightFor(TooltipTextRole role) const noexcept {
    return (role == TooltipTextRole::Title) ? titleLineHeight : smallLineHeight;
  }
};

using TooltipMeasureTextFn =
    std::function<float(TooltipTextRole role, std::string_view text)>;

struct TooltipRectF {
  float x = 0.0f;
  float y = 0.0f;
  float w = 0.0f;
  float h = 0.0f;
};

struct TooltipPositionedSlot {
  TooltipRectF slotRect;
  TooltipTileSlot slot;
  bool flushInGroup = false;
  int32_t groupFrameIndex = -1;
};

struct TooltipPositionedField {
  std::string label;
  std::string value;
  float labelX = 0.0f;
  float valueX = 0.0f;
  float y = 0.0f;
  TooltipFieldTone tone = TooltipFieldTone::Default;
  std::optional<TooltipRectF> swatchRect;
  std::optional<TooltipColorSwatch> swatchColor;
};

struct TooltipPositionedSection {
  std::string title;
  float titleX = 0.0f;
  float titleY = 0.0f;
  std::vector<TooltipRectF> groupFrames;
  std::vector<TooltipPositionedSlot> slots;
  std::vector<TooltipTileSlot> animatedFrames;
};

struct TooltipPositionedLabel {
  float x = 0.0f;
  float y = 0.0f;
  std::string text;
};

struct TooltipPositionedAttribute {
  float dotCx = 0.0f;
  float dotCy = 0.0f;
  float dotR = 0.0f;
  float textX = 0.0f;
  float y = 0.0f;
  std::string_view label;
  TooltipAttributeTone tone = TooltipAttributeTone::Neutral;
};

struct TooltipPositionedAttributeGroup {
  TooltipPositionedLabel header;
  std::vector<TooltipPositionedAttribute> items;
};

struct TooltipFontSizes {
  float title = 15.0f;
  float body = 13.0f;
  float tag = 10.0f;
};

[[nodiscard]] constexpr float computeTooltipFontScale(float tileSize) noexcept {
  const float clampedTile =
      (tileSize < 24.0f) ? 24.0f : (tileSize > 96.0f ? 96.0f : tileSize);
  const float ratio = clampedTile / 32.0f;
  const float tileScale = (ratio < 0.85f) ? 0.85f : (ratio > 3.0f ? 3.0f : ratio);
  return (tileScale <= 1.0f) ? tileScale : (1.0f + (tileScale - 1.0f) * 0.35f);
}

[[nodiscard]] TooltipFontSizes computeTooltipFontSizes(float baseFontSize,
                                                       float tileSize) noexcept;

struct TooltipLayoutScale {
  float dpiScale = 1.0f;
  float tileSize = 32.0f;
  float tileScale = 1.0f;
  float fontScale = 1.0f;
  float uiScale = 1.0f; // dpiScale * tileScale
  TooltipTextMetrics textMetrics{};
};

struct TooltipLayoutOptions {
  float tileSize = 32.0f;
  TooltipTextMetrics textMetrics{};
};

struct TooltipCardLayout {
  TooltipLayoutScale scale;
  float width = 0.0f;
  float height = 0.0f;
  float padding = 0.0f;
  TooltipRectF headerSlot;
  float titleX = 0.0f;
  float titleY = 0.0f;
  float subtitleY = 0.0f;
  float dividerY = 0.0f;
  float colDividerX = 0.0f;
  float colDividerTop = 0.0f;
  float colDividerBottom = 0.0f;
  std::optional<TooltipPositionedLabel> leftFieldsHeader;
  std::vector<TooltipPositionedField> leftFields;
  std::optional<TooltipRectF> leftDivider;
  std::vector<TooltipPositionedAttributeGroup> attributeGroups;
  std::vector<TooltipPositionedSection> rightSections;
  std::optional<float> footerDividerY;
  std::vector<TooltipPositionedLabel> footerLines;
};

[[nodiscard]] TooltipCardLayout
computeTooltipCardLayout(const TooltipCardData &card,
                         const TooltipMeasureTextFn &measureText,
                         float dpiScale = 1.0f,
                         TooltipLayoutOptions options = {});

} // namespace MapEditor::UI
