#pragma once

#include "Core/Tooltips/TooltipCardModel.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::UI {

// Pure ImGui-free geometry calculator for brush & map tooltip cards.
// Zero ImGui or GPU dependencies so headless CTest targets can verify layout
// invariants directly.

inline constexpr float kTooltipCullPadX = 280.0f;
inline constexpr float kTooltipCullPadY = 420.0f;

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

struct TooltipPointF {
  float x = 0.0f;
  float y = 0.0f;
};

struct TooltipRectF {
  float x = 0.0f;
  float y = 0.0f;
  float w = 0.0f;
  float h = 0.0f;
};

struct TooltipPositionedSlot {
  TooltipRectF slotRect;
  Core::Tooltips::TooltipTileSlot slot;
  bool flushInGroup = false;
  int32_t groupFrameIndex = -1;
};

struct TooltipPositionedField {
  std::string label;
  std::string value;
  float labelX = 0.0f;
  float valueX = 0.0f;
  float y = 0.0f;
  Core::Tooltips::TooltipFieldTone tone =
      Core::Tooltips::TooltipFieldTone::Default;
  std::optional<TooltipRectF> swatchRect;
  std::optional<Core::Tooltips::TooltipColorSwatch> swatchColor;
  // Non-empty when field.wrap was enabled; borrows from card field values or
  // static kTruncationMarker.
  std::vector<std::string_view> wrappedLines;
  float lineAdvance = 0.0f;
};

struct TooltipPositionedSection {
  std::string title;
  float titleX = 0.0f;
  float titleY = 0.0f;
  std::optional<float> dividerY;
  std::vector<TooltipRectF> groupFrames;
  std::vector<TooltipPositionedSlot> slots;
  std::vector<Core::Tooltips::TooltipTileSlot> animatedFrames;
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
  Core::Tooltips::TooltipAttributeTone tone =
      Core::Tooltips::TooltipAttributeTone::Neutral;
};

struct TooltipPositionedAttributeGroup {
  TooltipPositionedLabel header;
  std::vector<TooltipPositionedAttribute> items;
};

struct TooltipLayoutScale {
  float dpiScale = 1.0f;
  float tileSize = 32.0f;
  float tileScale = 1.0f;
  float uiScale = 1.0f; // dpiScale * tileScale
  TooltipTextMetrics textMetrics{};
};

struct TooltipLayoutOptions {
  float tileSize = 32.0f;
  TooltipTextMetrics textMetrics{};
  // Optional constraints used by single-column map cards (0 keeps brush defaults).
  float minCardWidth = 0.0f;
  float maxCardWidth = 0.0f;
  bool stackSectionsVertically = false;
  bool compactHeader = false;
};

struct TooltipCardLayout {
  TooltipLayoutScale scale;
  float width = 0.0f;
  float height = 0.0f;
  float padding = 0.0f;
  TooltipRectF headerSlot;
  std::optional<TooltipRectF> headerRightPillRect;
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
  std::optional<TooltipRectF> textWellRect;
  float textWellDividerY = 0.0f;
  float textWellPadX = 0.0f;
  float textWellPadY = 0.0f;
  float textWellLineAdvance = 0.0f;
  // Borrows from card.readableText or static kTruncationMarker.
  std::vector<std::string_view> readableTextLines;
  bool readableTextTruncated = false;
  std::vector<TooltipPositionedSection> rightSections;
  std::optional<float> footerDividerY;
  std::vector<TooltipPositionedLabel> footerLines;
};

// Note: returned wrappedLines / readableTextLines / attribute labels borrow
// from `card` (and static kTruncationMarker). Keep `card` alive while using
// `layout`.
[[nodiscard]] TooltipCardLayout
computeTooltipCardLayout(const Core::Tooltips::TooltipCardData &card,
                         const TooltipMeasureTextFn &measureText,
                         float dpiScale = 1.0f,
                         TooltipLayoutOptions options = {});

// Pre-layout anchor frustum test using DPI-scaled conservative margins.
[[nodiscard]] bool isTooltipAnchorInCullBounds(float anchorCenterX,
                                               float anchorTopY,
                                               const TooltipRectF &viewport,
                                               float dpiScale = 1.0f) noexcept;

// Exact post-layout card rectangle intersection test against viewport bounds.
[[nodiscard]] bool
doesTooltipRectIntersectViewport(const TooltipRectF &cardRect,
                                 const TooltipRectF &viewport) noexcept;

} // namespace MapEditor::UI
