#pragma once

#include "Core/Tooltips/TooltipCardModel.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::UI {

// Brush-specific tooltip facts & builder over pure Core::Tooltips::* card DTOs.

enum class TooltipDecayStatus : uint8_t {
  None = 0,
  Transforms,
  Vanishes,
  Loop,
  Invalid,
  Unknown,
};

struct TooltipItemFlagFacts {
  bool unpassable = false;
  bool moveable = false;
  bool pickupable = false;
  bool stackable = false;
  bool blockMissiles = false;
  bool blockPathfinder = false;
  // Directional floor-change flags (general floorChange is fallback only if
  // none of these directional bits are set).
  bool floorChangeDown = false;
  bool floorChangeNorth = false;
  bool floorChangeSouth = false;
  bool floorChangeEast = false;
  bool floorChangeWest = false;
  bool floorChange = false;
  // Special object roles.
  bool isContainer = false;
  bool isTeleport = false;
  bool isMagicField = false;
  bool isBed = false;
  bool isDepot = false;
  bool isMailbox = false;
  bool isTrashHolder = false;
  bool isFluidContainer = false;
  bool isPodium = false;
  bool isDoor = false;
  bool isKey = false;
  // Secondary behavior flags.
  bool hasElevation = false;
  bool fullTile = false;
  bool readable = false;
  bool writeable = false;
  bool forceUse = false;
  bool distRead = false;
  bool rotatable = false;
  bool hangable = false;
  bool hookSouth = false;
  bool hookEast = false;
  bool decays = false;
};

struct TooltipDecayNodeInfo {
  bool exists = false;
  bool configured = false;
  bool targetKnown = false;
  uint32_t targetId = 0;
  bool durationKnown = false;
  uint32_t durationSeconds = 0;
  bool hasDecaysFlag = false;
};

using TooltipDecayLookupFn =
    std::function<TooltipDecayNodeInfo(uint32_t itemId)>;

struct TooltipDecaySummary {
  TooltipDecayStatus status = TooltipDecayStatus::None;
  uint32_t totalDurationSeconds = 0;
  std::vector<uint32_t> targetIds;
  bool terminatesEmpty = false;
  uint32_t sourceItemId = 0;
};

struct TooltipItemVisualFacts {
  bool hasLight = false;
  uint8_t lightIntensity = 0;
  uint8_t lightColor = 0;
  std::optional<Core::Tooltips::TooltipColorSwatch> lightSwatch;
  bool hasMinimapColor = false;
  uint8_t minimapColor = 0;
  std::optional<Core::Tooltips::TooltipColorSwatch> minimapSwatch;
};

struct TooltipBrushFacts {
  std::string name;
  std::string kind;
  Core::Tooltips::TooltipCardAccent accent =
      Core::Tooltips::TooltipCardAccent::Default;
  Core::Tooltips::TooltipHeaderBadge headerBadge =
      Core::Tooltips::TooltipHeaderBadge::None;
  uint32_t primaryItemId = 0;
  uint32_t primaryClientId = 0;
  std::vector<uint32_t> variantIds;
  std::vector<uint32_t> doodadSingleIds;
  std::vector<Core::Tooltips::TooltipCompositePreview> doodadComposites;
  std::optional<TooltipItemFlagFacts> primaryFlags;
  std::vector<TooltipItemFlagFacts> flagItems;
  TooltipItemVisualFacts visual{};
  std::vector<uint32_t> rotateToIds;
  TooltipDecaySummary decay{};
  std::optional<std::array<uint32_t, 13>> defaultAutoborder;
  bool defaultAutoborderOuter = true;
  std::optional<std::array<uint32_t, 13>> optionalBorder;
  std::array<uint32_t, 17> wallAlignments{};
  std::array<Core::Tooltips::TooltipSpriteSpan, 17> wallAlignmentSpans{};
  std::vector<uint32_t> wallDoors;
  std::array<uint32_t, 14> alignedBorderItems{};
  std::array<uint32_t, 7> tableAlignments{};
  std::string borderUsedBy;
  // Optional search / Filter-all context (empty in normal mode).
  std::string searchOriginLine;
  std::string searchHintLine;
};

// Pure helpers (1:1 REDUX-WX parity).
[[nodiscard]] std::vector<std::string_view>
describeTooltipFlags(const TooltipItemFlagFacts &flags);

[[nodiscard]] Core::Tooltips::TooltipAttributeTone
toneForTooltipAttribute(std::string_view label) noexcept;

[[nodiscard]] std::string formatTypeSubtitle(std::string_view kind,
                                             uint32_t serverId,
                                             uint32_t clientId);

[[nodiscard]] std::string formatCompactDuration(uint32_t seconds);

[[nodiscard]] size_t selectTooltipAnimatedFrameIndex(size_t frameCount,
                                                     uint32_t step) noexcept;

[[nodiscard]] Core::Tooltips::TooltipCompositeBoundsF
computeCompositeBoundsF(
    const Core::Tooltips::TooltipCompositePreview &comp) noexcept;

[[nodiscard]] TooltipDecaySummary
resolveTooltipDecaySummary(uint32_t rootItemId,
                           const TooltipDecayLookupFn &lookup);

[[nodiscard]] Core::Tooltips::TooltipCardData
buildBrushTooltipCardData(const TooltipBrushFacts &input);

namespace TooltipDetail {

void populateBrushVisualGrids(const TooltipBrushFacts &input,
                              Core::Tooltips::TooltipCardData &card);

} // namespace TooltipDetail

} // namespace MapEditor::UI
