#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Core::Tooltips {

// Pure stdlib-only card data model shared by brush palette tooltips and
// modular map cards. Zero ImGui, GPU, Domain, or Services dependencies so
// Core/ remains strictly isolated and ENGINE_ONLY tests link standalone.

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
  // Map-card accents (Door is reused)
  Item,
  Text,
  Teleport,
  Depot,
  Waypoint,
  TownTemple,
  House,
  Zone,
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
  ActionId,
  UniqueId,
  DoorId,
  DepotId,
  ReadableText,
  Teleport,
  Waypoint,
  Body,
};

enum class TooltipTagAnchor : uint8_t {
  TopLeft = 0,
  TopRight,
  BottomLeft,
  BottomRight,
};

enum class TooltipOverflowStyle : uint8_t {
  SuffixPlus = 0, // Palette style: "12+"
  PrefixPlus,     // Container empty/overflow summary style: "+28"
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

struct TooltipCustomBadge {
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;
  std::string fullLabel;
  std::string shortLabel;
};

struct TooltipSpriteSpan {
  int x = 1;
  int y = 1;
  int offsetX = 0;
  int offsetY = 0;
};

struct TooltipTileSlot {
  uint32_t itemId = 0;
  std::optional<uint16_t> subtype;
  uint16_t stackCount = 0;
  std::string_view tag;
  std::string_view emptyLabel;
  uint16_t overflowCount = 0;
  TooltipOverflowStyle overflowStyle = TooltipOverflowStyle::SuffixPlus;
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
  bool wrap = false;
  uint8_t maxWrapLines = 8;
};

struct TooltipAttributeItem {
  std::string_view label;
  TooltipAttributeTone tone = TooltipAttributeTone::Neutral;
};

struct TooltipAttributeGroup {
  std::string title;
  std::vector<TooltipAttributeItem> items;
};

struct TooltipCardData {
  std::string title;
  std::string subtitle;
  std::string headerRightPill;
  TooltipCardAccent accent = TooltipCardAccent::Default;
  std::optional<TooltipColorSwatch> headerAccentOverride;
  TooltipHeaderBadge headerBadge = TooltipHeaderBadge::None;
  std::optional<TooltipCustomBadge> headerCustomBadge;
  uint32_t headerItemId = 0;
  std::optional<uint16_t> headerSubtype;
  std::vector<TooltipField> leftFields;
  std::vector<TooltipAttributeGroup> attributeGroups;
  // Optional sunken readable text well (books, scrolls, letters, signs).
  std::string readableText;
  uint8_t maxReadableTextLines = 12;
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

} // namespace MapEditor::Core::Tooltips
