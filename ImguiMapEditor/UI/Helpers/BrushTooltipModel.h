#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::UI {

// Pure ImGui-free brush & item tooltip card data model (1:1 REDUX-WX parity).
// Zero ImGui, OpenGL, Brush*, or ItemDefinitionStore dependencies so headless
// CTest binaries link and run standalone.

enum class TooltipCardAccent : uint8_t {
  Default = 0,
  Ground,
  Wall,
  WallDecoration,
  Door,
  Doodad,
  Table,
  Carpet,
  Border,
};

enum class TooltipAttributeTone : uint8_t {
  Neutral = 0,
  Positive,
  Warning,
  Accent,
};

enum class TooltipFieldTone : uint8_t {
  Default = 0,
  Accent,
};

enum class TooltipDecayStatus : uint8_t {
  None = 0,
  Transforms,
  Vanishes,
  Loop,
  Invalid,
  Unknown,
};

enum class TooltipTagAnchor : uint8_t {
  TopLeft = 0,
  TopRight,
  BottomLeft,
  BottomRight,
};

enum class TooltipHeaderBadge : uint8_t {
  None = 0,
  Spawn,
  NpcSpawn,
  House,
  GuildHall,
  HouseExit,
  TownTemple,
  Waypoint,
  TechInvisibleStair,
  TechInvisibleWalkable,
  TechInvisibleWall,
  TechPrimalLight,
  ZonePZ,
  ZoneNoPvP,
  ZoneNoLogout,
  ZonePvP,
  OptionalBorder,
  Eraser,
};

struct TooltipColorSwatch {
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;
};

struct TooltipSpriteSpan {
  int x = 1;
  int y = 1;
  int offsetX = 0;
  int offsetY = 0;
};

struct TooltipTileSlot {
  uint32_t itemId = 0;
  std::string_view tag;
  std::string_view emptyLabel;
  uint16_t overflowCount = 0;
  bool renderEmptySlot = false;
  TooltipTagAnchor tagAnchor = TooltipTagAnchor::TopLeft;

  [[nodiscard]] bool isEmpty() const noexcept {
    return itemId == 0 && overflowCount == 0 && !renderEmptySlot &&
           emptyLabel.empty();
  }
};

struct TooltipCompositeCell {
  int x = 0;
  int y = 0;
  uint32_t itemId = 0;
  // Client sprite grid footprint in 32x32 tiles; multi-tile items extend
  // left/up from anchor (x, y).
  int spanX = 1;
  int spanY = 1;
  int z = 0;
  // Client sprite draw offset in 32px tile pixels (subtracted on draw).
  int offsetX = 0;
  int offsetY = 0;
};

struct TooltipCompositePreview {
  int alternativeIndex = 0;
  std::vector<TooltipCompositeCell> cells;
};

struct TooltipCompositeBoundsF {
  float minX = 0.0f;
  float minY = 0.0f;
  float width = 1.0f;
  float height = 1.0f;
};

struct TooltipSpatialGrid {
  std::string title;
  int cols = 3;
  int rows = 3;
  bool dockRightOfPrevious = false;
  bool fitToPreviousHeight = false;
  // Row-major entries (slots.size() <= cols * rows).
  // Rendered empty wells keep renderEmptySlot == true (!isEmpty()); entries
  // with isEmpty() == true are skipped.
  std::vector<TooltipTileSlot> slots;
  // Optional animation sequence displayed inside a single-slot grid (e.g.
  // "Decays to").
  std::vector<TooltipTileSlot> animatedFrames;
};

struct TooltipField {
  std::string label;
  std::string value;
  TooltipFieldTone tone = TooltipFieldTone::Default;
  std::optional<TooltipColorSwatch> swatch;
};

struct TooltipAttributeItem {
  std::string_view label;
  TooltipAttributeTone tone = TooltipAttributeTone::Neutral;
};

struct TooltipAttributeGroup {
  std::string title;
  std::vector<TooltipAttributeItem> items;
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
  std::optional<TooltipColorSwatch> lightSwatch;
  bool hasMinimapColor = false;
  uint8_t minimapColor = 0;
  std::optional<TooltipColorSwatch> minimapSwatch;
};

struct TooltipBrushFacts {
  std::string name;
  std::string kind;
  TooltipCardAccent accent = TooltipCardAccent::Default;
  TooltipHeaderBadge headerBadge = TooltipHeaderBadge::None;
  uint32_t primaryItemId = 0;
  uint32_t primaryClientId = 0;
  std::vector<uint32_t> variantIds;
  std::vector<uint32_t> doodadSingleIds;
  std::vector<TooltipCompositePreview> doodadComposites;
  std::optional<TooltipItemFlagFacts> primaryFlags;
  std::vector<TooltipItemFlagFacts> flagItems;
  TooltipItemVisualFacts visual{};
  std::vector<uint32_t> rotateToIds;
  TooltipDecaySummary decay{};
  std::optional<std::array<uint32_t, 13>> defaultAutoborder;
  bool defaultAutoborderOuter = true;
  std::optional<std::array<uint32_t, 13>> optionalBorder;
  std::array<uint32_t, 17> wallAlignments{};
  std::array<TooltipSpriteSpan, 17> wallAlignmentSpans{};
  std::vector<uint32_t> wallDoors;
  std::array<uint32_t, 14> alignedBorderItems{};
  std::array<uint32_t, 7> tableAlignments{};
  std::string borderUsedBy;
  // Optional search / Filter-all context (empty in normal mode).
  std::string searchOriginLine;
  std::string searchHintLine;
};

struct TooltipItemFacts {
  uint32_t serverId = 0;
  uint32_t clientId = 0;
  std::string name;
  std::string kind = "Item";
  TooltipItemFlagFacts flags{};
  TooltipItemVisualFacts visual{};
  std::vector<uint32_t> rotateToIds;
  TooltipDecaySummary decay{};
};

struct TooltipCardData {
  std::string title;
  std::string subtitle;
  TooltipCardAccent accent = TooltipCardAccent::Default;
  TooltipHeaderBadge headerBadge = TooltipHeaderBadge::None;
  uint32_t headerItemId = 0;
  std::vector<TooltipField> leftFields;
  std::vector<TooltipAttributeGroup> attributeGroups;
  std::string variantsTitle = "Tiles";
  int variantCols = 4;
  std::vector<TooltipTileSlot> variantSlots;
  std::vector<TooltipSpatialGrid> spatialGrids;
  std::optional<TooltipCompositePreview> wallLayoutComposite;
  std::string compositesTitle = "Composites";
  std::vector<TooltipCompositePreview> composites;
  bool twoColumn = false;
  // Optional full-width search context footer (empty in normal mode).
  std::string searchOriginLine;
  std::string searchHintLine;
};

// Pure helpers (1:1 REDUX-WX parity).
[[nodiscard]] std::vector<std::string_view>
describeTooltipFlags(const TooltipItemFlagFacts &flags);

[[nodiscard]] TooltipAttributeTone
toneForTooltipAttribute(std::string_view label) noexcept;

[[nodiscard]] std::string formatTypeSubtitle(std::string_view kind,
                                             uint32_t serverId,
                                             uint32_t clientId);

[[nodiscard]] std::string formatCompactDuration(uint32_t seconds);

[[nodiscard]] size_t selectTooltipAnimatedFrameIndex(size_t frameCount,
                                                     uint32_t step) noexcept;

[[nodiscard]] TooltipCompositeBoundsF
computeCompositeBoundsF(const TooltipCompositePreview &comp) noexcept;

[[nodiscard]] TooltipDecaySummary
resolveTooltipDecaySummary(uint32_t rootItemId,
                           const TooltipDecayLookupFn &lookup);

[[nodiscard]] TooltipCardData
buildBrushTooltipCardData(const TooltipBrushFacts &input);

[[nodiscard]] TooltipCardData
buildItemTooltipCardData(const TooltipItemFacts &input);

namespace TooltipDetail {

void populateBrushVisualGrids(const TooltipBrushFacts &input,
                              TooltipCardData &card);

void appendItemVisualGrids(std::span<const uint32_t> rotateToIds,
                           const TooltipDecaySummary &decay,
                           TooltipCardData &card);

} // namespace TooltipDetail

} // namespace MapEditor::UI
