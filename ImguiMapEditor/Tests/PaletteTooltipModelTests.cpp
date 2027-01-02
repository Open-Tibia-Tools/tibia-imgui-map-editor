#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/FlagBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/SpawnBrush.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/Tile.h"
#include "Domain/Tileset/Tileset.h"
#include "IO/ISpriteSource.h"
#include "IO/ItemXmlReader.h"
#include "Rendering/Sprites/UiSpriteFactory.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/ItemDefinitionResolver.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/ImGuiContextData.h"
#include "UI/Core/Typography.h"
#include "UI/Helpers/BrushTooltipCollector.h"
#include "UI/Helpers/BrushTooltipLayout.h"
#include "UI/Helpers/BrushTooltipModel.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Widgets/PaletteTooltipCard.h"
#include "UI/Widgets/PaletteTooltipPainter.h"
#include "Tests/TestEntry.h"
#include "UI/Widgets/TilesetGridCellRenderer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Core::Tooltips;
using namespace MapEditor::Domain;
using namespace MapEditor::Services;
using namespace MapEditor::UI;

namespace {

void require(bool condition, std::string_view message) {
  if (!condition) throw std::runtime_error(std::string(message));
}
bool near(float a, float b, float eps = 0.25f) noexcept { return std::abs(a - b) <= eps; }

struct ScopedTempFile {
  std::filesystem::path path;
  explicit ScopedTempFile(std::filesystem::path p) : path(std::move(p)) {}
  ~ScopedTempFile() { std::error_code ec; std::filesystem::remove(path, ec); }
};

std::filesystem::path makeTempPath(std::string_view stem, std::string_view ext) {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  return std::filesystem::temp_directory_path() /
         (std::string(stem) + "_" + std::to_string(stamp) + std::string(ext));
}

float fixedMeasure(TooltipTextRole role, std::string_view text) {
  return static_cast<float>(text.size()) * ((role == TooltipTextRole::Title) ? 8.0f : 6.5f);
}

void testSubtitlesAndDurations() {
  require(formatTypeSubtitle("Ground", 4526, 106) == "Ground  |  SID 4526 / CID 106" &&
              formatTypeSubtitle("RAW", 100, 0) == "RAW  |  #100" &&
              formatTypeSubtitle("Item", 0, 55) == "Item  |  CID 55" &&
              formatTypeSubtitle("Creature", 0, 0) == "Creature" &&
              formatTypeSubtitle("", 10, 20) == "SID 10 / CID 20",
          "formatTypeSubtitle mismatch");
  require(formatCompactDuration(0).empty() && formatCompactDuration(45) == "45s" &&
              formatCompactDuration(60) == "1m" && formatCompactDuration(125) == "2m 5s" &&
              formatCompactDuration(3600) == "1h" && formatCompactDuration(3720) == "1h 2m",
          "formatCompactDuration mismatch");
}

void testFlagsTonesCapsAndProperties() {
  TooltipItemFlagFacts all;
  all.unpassable = all.moveable = all.pickupable = all.stackable = all.blockMissiles = all.blockPathfinder = true;
  all.floorChangeDown = all.floorChangeNorth = all.floorChangeSouth = all.floorChangeEast = all.floorChangeWest = all.floorChange = true;
  all.isContainer = all.isTeleport = all.isMagicField = all.isBed = all.isDepot = all.isMailbox = true;
  all.isTrashHolder = all.isFluidContainer = all.isPodium = all.isDoor = all.isKey = all.hasElevation = true;
  all.fullTile = all.readable = all.writeable = all.forceUse = all.distRead = all.rotatable = true;
  all.hangable = all.hookSouth = all.hookEast = true;

  const auto described = describeTooltipFlags(all);
  require(described.size() == 32 && described[0] == "Unpassable" && described[1] == "Moveable" &&
              described[2] == "Pickupable" && described[6] == "Floor change: Down" && described.back() == "Hook east" &&
              std::ranges::find(described, "Floor change") == described.end(),
          "33-flag priority ordering or generic Floor change suppression mismatch");

  TooltipItemFlagFacts genericFc; genericFc.floorChange = true;
  const auto genDesc = describeTooltipFlags(genericFc);
  require(genDesc.size() == 3 && genDesc[0] == "Walkable" && genDesc[1] == "Unmovable" && genDesc[2] == "Floor change",
          "Default Walkable/Unmovable + generic Floor change mismatch");

  require(toneForTooltipAttribute("Walkable") == TooltipAttributeTone::Positive &&
              toneForTooltipAttribute("Moveable") == TooltipAttributeTone::Positive &&
              toneForTooltipAttribute("Unpassable") == TooltipAttributeTone::Warning &&
              toneForTooltipAttribute("Blocks missiles") == TooltipAttributeTone::Warning &&
              toneForTooltipAttribute("Teleport") == TooltipAttributeTone::Accent &&
              toneForTooltipAttribute("Floor change: Down") == TooltipAttributeTone::Accent &&
              toneForTooltipAttribute("Container") == TooltipAttributeTone::Accent &&
              toneForTooltipAttribute("Pickupable") == TooltipAttributeTone::Neutral &&
              toneForTooltipAttribute("Hook south") == TooltipAttributeTone::Neutral,
          "Attribute dot tone classification mismatch");

  TooltipBrushFacts splitIn{.name = "Split", .kind = "Ground", .primaryFlags = TooltipItemFlagFacts{},
                            .flagItems = {TooltipItemFlagFacts{.isTeleport = true}}};
  const TooltipCardData splitCard = buildBrushTooltipCardData(splitIn);
  require(splitCard.attributeGroups.size() == 2 && splitCard.attributeGroups[0].title == "Main brush" &&
              splitCard.attributeGroups[1].title == "Others" && splitCard.attributeGroups[1].items.size() == 1 &&
              splitCard.attributeGroups[1].items[0].label == "Teleport",
          "Main brush / Others attribute split mismatch");
}

void testDecayGraphAndNegativeXmlOverride() {
  std::unordered_map<uint32_t, TooltipDecayNodeInfo> graph{
      {100, {true, true, true, 101, true, 30, true}}, {101, {true, false, false, 0, false, 0, false}},
      {200, {true, true, true, 201, true, 40, true}}, {201, {true, true, true, 0, true, 50, true}},
      {300, {true, true, true, 301, true, 20, true}}, {301, {true, true, true, 300, true, 40, true}},
      {400, {true, true, true, 999, true, 10, true}}, {500, {true, false, false, 0, false, 0, true}},
  };
  auto lookup = [&](uint32_t id) {
    auto it = graph.find(id);
    return it != graph.end() ? it->second : TooltipDecayNodeInfo{};
  };

  const auto tr = resolveTooltipDecaySummary(100, lookup);
  const auto va = resolveTooltipDecaySummary(200, lookup);
  const auto lp = resolveTooltipDecaySummary(300, lookup);
  require(tr.status == TooltipDecayStatus::Transforms && tr.totalDurationSeconds == 30 &&
              tr.targetIds == std::vector<uint32_t>{101} && !tr.terminatesEmpty &&
              va.status == TooltipDecayStatus::Vanishes && va.totalDurationSeconds == 90 &&
              va.targetIds == std::vector<uint32_t>{201} && va.terminatesEmpty &&
              lp.status == TooltipDecayStatus::Loop && lp.totalDurationSeconds == 60 &&
              lp.targetIds == std::vector<uint32_t>{301} &&
              resolveTooltipDecaySummary(400, lookup).status == TooltipDecayStatus::Invalid &&
              resolveTooltipDecaySummary(500, lookup).status == TooltipDecayStatus::Unknown &&
              resolveTooltipDecaySummary(999, lookup).status == TooltipDecayStatus::None,
          "Decay graph states (Transforms/Vanishes/Loop/Invalid/Unknown/None) failed");

  const auto xmlPath = makeTempPath("tme_tooltip_neg_decay", ".xml");
  ScopedTempFile guard(xmlPath);
  {
    std::ofstream out(xmlPath);
    out << R"(<?xml version="1.0" encoding="UTF-8"?>
<items>
  <item id="601" name="disabled decay"><attribute key="decayTo" value="-1" /><attribute key="duration" value="30" /></item>
  <item id="602" name="vanishing fire"><attribute key="decayTo" value="0" /><attribute key="duration" value="45" /></item>
  <item id="603" name="otb decay xml no target"><attribute key="duration" value="30" /></item>
  <item id="604" name="decaytime alias"><attribute key="decayTo" value="602" /><attribute key="decaytime" value="75" /></item>
</items>
)";
  }
  const auto xml = IO::ItemXmlReader::load(xmlPath);
  require(xml.success && xml.items.size() == 4, "ItemXmlReader failed on decay XML");
  std::vector<ItemType> items(4);
  for (size_t i = 0; i < 4; ++i) { items[i].server_id = items[i].client_id = static_cast<uint16_t>(601 + i); }
  items[0].flags = ItemFlag::Decays; items[0].decayTo = 777;
  items[2].flags = ItemFlag::Decays; // OTB Decays without XML decayTo
  for (const auto &frag : xml.items)
    for (auto &it : items)
      if (it.server_id == frag.server_id) ItemDefinitionResolver::mergeXmlOverride(it, frag);
  ItemDefinitionResolver::normalizeResolvedItemTypes(items);
  require(!items[0].decays() && items[0].decayTo == 0 && !items[0].decay_target_known &&
              items[1].decays() && items[1].decayTo == 0 && items[1].decay_target_known && items[1].decayDuration == 45 &&
              items[2].decays() && !items[2].decay_target_known &&
              items[3].decays() && items[3].decayTo == 602 && items[3].decay_target_known && items[3].decayDuration == 75,
          "XML decayTo=-1/0/omitted/decaytime resolution mismatch");
}

void testAllNineRightColumnGrids() {
  // 1-3: Ground Variants + Default Autoborder (outer/inner) + Side Corners + Optional Border
  std::array<uint32_t, 13> border{0, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22};
  TooltipBrushFacts gOuter{.name = "Grass", .kind = "Ground", .accent = TooltipCardAccent::Ground,
                           .primaryItemId = 100, .variantIds = {100, 101, 102, 103, 104},
                           .defaultAutoborder = border, .defaultAutoborderOuter = true, .optionalBorder = border};
  const auto gc = buildBrushTooltipCardData(gOuter);
  require(gc.twoColumn && gc.variantsTitle == "Ground Variants" && gc.variantCols == 4 &&
              gc.variantSlots.size() == 4 && gc.variantSlots[3].overflowCount == 2,
          "Ground Variants 1x4 + overflow mismatch");
  require(gc.spatialGrids.size() == 3 && gc.spatialGrids[0].title == "Default Autoborder" &&
              gc.spatialGrids[0].slots[0].tag == "CSE" && gc.spatialGrids[0].slots[4].tag == "Base" &&
              gc.spatialGrids[1].dockRightOfPrevious && gc.spatialGrids[1].fitToPreviousHeight &&
              gc.spatialGrids[1].rows == 4 && gc.spatialGrids[1].slots[0].tag == "SE" &&
              gc.spatialGrids[2].title == "Optional Border" && gc.spatialGrids[2].slots[4].isEmpty(),
          "Default Autoborder outer + docked 1x4 Side Corners + Optional Border mismatch");

  TooltipBrushFacts gInner = gOuter; gInner.defaultAutoborderOuter = false; gInner.optionalBorder.reset();
  const auto gic = buildBrushTooltipCardData(gInner);
  require(gic.spatialGrids.size() == 2 && gic.spatialGrids[0].slots[0].tag == "NW" &&
              gic.spatialGrids[1].slots[0].tag == "CNW",
          "Default Autoborder inner orientation + docked inner Side Corners mismatch");

  // 4: Wall Layout 3x3 hollow room vs Wall Pieces + Doors
  TooltipBrushFacts wallRoom{.name = "Stone Wall", .kind = "Wall", .accent = TooltipCardAccent::Wall};
  wallRoom.wallAlignments[12] = 301; wallRoom.wallAlignments[6] = 302; wallRoom.wallAlignments[10] = 303;
  wallRoom.wallAlignments[9] = 304;  wallRoom.wallAlignments[5] = 305; wallRoom.wallAlignments[3] = 306;
  wallRoom.wallDoors = {401, 402, 403, 404, 405};
  const auto wrc = buildBrushTooltipCardData(wallRoom);
  require(wrc.wallLayoutComposite.has_value() && wrc.wallLayoutComposite->cells.size() == 8 &&
              wrc.spatialGrids.size() == 1 && wrc.spatialGrids[0].title == "Doors" &&
              wrc.spatialGrids[0].slots.size() == 4 && wrc.spatialGrids[0].slots[3].overflowCount == 2,
          "Wall Layout 3x3 hollow room + Doors grid mismatch");

  TooltipBrushFacts wallLinear{.name = "Fence", .kind = "Wall", .accent = TooltipCardAccent::Wall};
  wallLinear.wallAlignments[6] = 310; wallLinear.wallAlignments[9] = 311;
  const auto wlc = buildBrushTooltipCardData(wallLinear);
  require(!wlc.wallLayoutComposite.has_value() && wlc.spatialGrids.size() == 1 &&
              wlc.spatialGrids[0].title == "Wall Pieces" && wlc.spatialGrids[0].slots.size() == 2,
          "Wall Pieces linear fallback mismatch");

  // 5: Carpet 3x2 (NS strip), 2x3 (EW strip), 3x3 + 1x4 Side Corners
  TooltipBrushFacts cNs{.name = "NS Carpet", .kind = "Carpet", .accent = TooltipCardAccent::Carpet};
  cNs.alignedBorderItems[1] = 1; cNs.alignedBorderItems[3] = 3;
  for (size_t i = 5; i <= 8; ++i) cNs.alignedBorderItems[i] = static_cast<uint32_t>(i);
  const auto cNsCard = buildBrushTooltipCardData(cNs);
  require(cNsCard.spatialGrids.size() == 1 && cNsCard.spatialGrids[0].cols == 3 &&
              cNsCard.spatialGrids[0].rows == 2, "Carpet 3x2 NS strip mismatch");

  TooltipBrushFacts cEw{.name = "EW Carpet", .kind = "Carpet", .accent = TooltipCardAccent::Carpet};
  cEw.alignedBorderItems[2] = 2; cEw.alignedBorderItems[4] = 4;
  for (size_t i = 5; i <= 8; ++i) cEw.alignedBorderItems[i] = static_cast<uint32_t>(i);
  const auto cEwCard = buildBrushTooltipCardData(cEw);
  require(cEwCard.spatialGrids.size() == 1 && cEwCard.spatialGrids[0].cols == 2 &&
              cEwCard.spatialGrids[0].rows == 3, "Carpet 2x3 EW strip mismatch");

  TooltipBrushFacts cFull{.name = "Full Carpet", .kind = "Carpet", .accent = TooltipCardAccent::Carpet};
  for (size_t i = 1; i < 14; ++i) cFull.alignedBorderItems[i] = static_cast<uint32_t>(700 + i);
  const auto cFullCard = buildBrushTooltipCardData(cFull);
  require(cFullCard.spatialGrids.size() == 2 && cFullCard.spatialGrids[0].cols == 3 &&
              cFullCard.spatialGrids[0].rows == 3 && cFullCard.spatialGrids[0].slots[4].tag == "Ctr" &&
              cFullCard.spatialGrids[1].dockRightOfPrevious && cFullCard.spatialGrids[1].rows == 4,
          "Full Carpet 3x3 + docked 1x4 Side Corners mismatch");

  // 6: Table 3x1 + docked 1x3 omitting Alone(6)
  TooltipBrushFacts tbl{.name = "Oak Table", .kind = "Table", .accent = TooltipCardAccent::Table};
  tbl.tableAlignments = {800, 801, 802, 803, 804, 805, 806};
  const auto tblCard = buildBrushTooltipCardData(tbl);
  require(tblCard.spatialGrids.size() == 2 && tblCard.spatialGrids[0].cols == 3 &&
              tblCard.spatialGrids[0].rows == 1 && tblCard.spatialGrids[1].dockRightOfPrevious &&
              !tblCard.spatialGrids[1].fitToPreviousHeight && tblCard.spatialGrids[1].rows == 3,
          "Table 3x1 + docked 1x3 layout mismatch");
  for (const auto &g : tblCard.spatialGrids) {
    for (const auto &s : g.slots) require(s.itemId != 806, "Table Layout must omit Alone(6)");
  }

  // 7: Doodad Composites dedup / z < 0 projection / Painter's sort + Items grid
  TooltipCompositePreview compA{.alternativeIndex = 0, .cells = {
      {.x = 1, .y = 1, .itemId = 902, .z = -1},
      {.x = 1, .y = 1, .itemId = 901, .z = 0},
      {.x = 0, .y = 1, .itemId = 900, .z = 0},
  }};
  TooltipCompositePreview compDup = compA; compDup.alternativeIndex = 1;
  TooltipCompositePreview compB{.alternativeIndex = 2, .cells = {{.x = 0, .y = 0, .itemId = 910, .z = 0}}};
  TooltipBrushFacts dood{.name = "Tree", .kind = "Doodad", .accent = TooltipCardAccent::Doodad,
                         .primaryItemId = 950, .doodadSingleIds = {950, 951, 952},
                         .doodadComposites = {compB, compA, compDup}};
  const auto doodCard = buildBrushTooltipCardData(dood);
  require(doodCard.variantsTitle == "Items" && doodCard.variantCols == 4 &&
              doodCard.compositesTitle == "Composites" && doodCard.composites.size() == 2,
          "Doodad Items + deduplicated Composites mismatch");
  const auto &firstComp = doodCard.composites[0].cells;
  require(firstComp.size() == 3 && firstComp[0].itemId == 900 && firstComp[1].itemId == 901 &&
              firstComp[2].itemId == 902 && firstComp[2].x == 0 && firstComp[2].y == 0,
          "Doodad z<0 projection or Painter's sort order mismatch");
}

void testCollectorCreatureRawAndBadges() {
  ClientDataService cd;
  ItemType grass; grass.server_id = 4526; grass.client_id = 106; grass.name = "grass";
  ItemType lamp; lamp.server_id = 1740; lamp.client_id = 2500; lamp.name = "lamp"; lamp.flags = ItemFlag::HookSouth;
  cd.setItems({grass, lamp});

  Outfit dragonOutfit{}; dragonOutfit.lookType = 34;
  CreatureBrush dragon("Dragon", dragonOutfit);
  const auto creatureCard = buildTooltipCardForBrush(dragon, TooltipCollectContext{.clientData = &cd});
  require(!creatureCard.twoColumn && creatureCard.title == "Dragon" &&
              creatureCard.subtitle == "Creature" && creatureCard.spatialGrids.empty(),
          "CreatureBrush must produce a 1-column card");

  RawBrush rawGrass(4526, cd.getItemTypeByServerId(4526)), rawLamp(1740);
  const auto rawGrassCard = buildTooltipCardForBrush(rawGrass, TooltipCollectContext{.clientData = &cd});
  const auto rawLampCard = buildTooltipCardForBrush(rawLamp, TooltipCollectContext{.clientData = &cd});
  require(rawGrassCard.title == "4526 - grass" && rawGrassCard.subtitle == "RAW  |  SID 4526 / CID 106" &&
              rawLampCard.title == "1740 - lamp (Hook South)",
          "RawBrush title/subtitle parity mismatch");

  FlagBrush pz(Domain::TileFlag::ProtectionZone, "Protection Zone");
  SpawnBrush spawn;
  require(buildTooltipCardForBrush(pz, {}).headerBadge == TooltipHeaderBadge::ZonePZ &&
              buildTooltipCardForBrush(spawn, {}).headerBadge == TooltipHeaderBadge::Spawn,
          "Tool/Zone brush headerBadge mismatch");
}

void testLayoutEngineInvariants() {
  TooltipCardData oneCol{.title = "Dragon", .subtitle = "Creature", .twoColumn = false};
  oneCol.leftFields.push_back({"Light", "Lvl 4"});
  const auto lay1 = computeTooltipCardLayout(oneCol, fixedMeasure, 1.0f);
  require(lay1.rightSections.empty() && lay1.colDividerX == 0.0f &&
              !lay1.footerDividerY.has_value() && lay1.footerLines.empty(),
          "1-column layout invariant mismatch");

  std::array<uint32_t, 13> border{0, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22};
  TooltipBrushFacts gFacts{.name = "Grass", .kind = "Ground", .accent = TooltipCardAccent::Ground,
                           .primaryItemId = 100, .variantIds = {100, 101, 102, 103},
                           .primaryFlags = TooltipItemFlagFacts{},
                           .defaultAutoborder = border, .defaultAutoborderOuter = true};
  gFacts.visual.hasMinimapColor = true; gFacts.visual.minimapColor = 24;
  gFacts.visual.minimapSwatch = TooltipColorSwatch{0, 180, 0};
  const auto gCard = buildBrushTooltipCardData(gFacts);
  const auto lay2 = computeTooltipCardLayout(gCard, fixedMeasure, 1.0f);
  require(lay2.rightSections.size() == 3 && lay2.colDividerX > 0.0f && !lay2.attributeGroups.empty() &&
              near(lay2.rightSections[1].titleY, lay2.attributeGroups[0].header.y),
          "2-column layout or Band-1/Band-2 horizontal sync mismatch");

  const auto &borderSec = lay2.rightSections[1], &sideSec = lay2.rightSections[2];
  const float borderH = (borderSec.slots.back().slotRect.y + borderSec.slots.back().slotRect.h) -
                        borderSec.slots.front().slotRect.y;
  const float sideH = (sideSec.slots.back().slotRect.y + sideSec.slots.back().slotRect.h) -
                      sideSec.slots.front().slotRect.y;
  require(sideSec.slots.size() == 4 && near(sideH, borderH, 0.5f) &&
              sideSec.slots[0].slotRect.w < borderSec.slots[0].slotRect.w,
          "Docked fitToPreviousHeight Side Corners geometry mismatch");

  TooltipCardData wideCard = gCard;
  wideCard.title = "Very Long Ground Brush Title That Exceeds Both Columns Combined For Surplus Distribution";
  const auto layWide = computeTooltipCardLayout(wideCard, fixedMeasure, 1.0f);
  const float expectedShift = (layWide.width - lay2.width) * 0.5f;
  require(layWide.width > lay2.width + 50.0f &&
              near(layWide.colDividerX - lay2.colDividerX, expectedShift, 0.5f) &&
              near(layWide.rightSections[0].titleX - lay2.rightSections[0].titleX, expectedShift, 0.5f),
          "Header Surplus Distribution symmetric shift mismatch");

  TooltipBrushFacts packIn{.name = "Rocks", .kind = "Doodad", .accent = TooltipCardAccent::Doodad};
  for (int i = 0; i < 6; ++i)
    packIn.doodadComposites.push_back(TooltipCompositePreview{i, {{0, 0, static_cast<uint32_t>(100 + i), 2, 1}, {1, 0, static_cast<uint32_t>(200 + i), 1, 1}}});
  const auto packLay = computeTooltipCardLayout(buildBrushTooltipCardData(packIn), fixedMeasure, 1.0f);
  require(packLay.rightSections.size() == 1 && packLay.rightSections[0].groupFrames.size() == 6 &&
              !packLay.rightSections[0].slots.empty() && packLay.rightSections[0].slots[0].flushInGroup &&
              packLay.rightSections[0].slots[0].groupFrameIndex == 0,
          "Doodad composite bin-packing frame count or flushInGroup mismatch");
  const auto &frames = packLay.rightSections[0].groupFrames;
  for (size_t i = 0; i < frames.size(); ++i)
    for (size_t j = i + 1; j < frames.size(); ++j)
      require((frames[i].x + frames[i].w <= frames[j].x + 0.05f) || (frames[j].x + frames[j].w <= frames[i].x + 0.05f) ||
                  (frames[i].y + frames[i].h <= frames[j].y + 0.05f) || (frames[j].y + frames[j].h <= frames[i].y + 0.05f),
              "Packed composite groupFrames must not overlap");

  TooltipCardData footerCard = gCard;
  footerCard.searchOriginLine = "From: Terrain / Nature"; footerCard.searchHintLine = "Double-click to jump";
  const auto layFooter = computeTooltipCardLayout(footerCard, fixedMeasure, 1.0f);
  require(layFooter.footerDividerY.has_value() && layFooter.footerLines.size() == 2 &&
              layFooter.footerLines[0].y > *layFooter.footerDividerY && layFooter.height > lay2.height,
          "Search footer divider and lines layout mismatch");
  const auto mNoCtx = queryTooltipTextMetricsImGui();
  require(mNoCtx.titleLineHeight == Typography::DEFAULT_BASE_SIZE &&
              mNoCtx.smallLineHeight == Typography::DEFAULT_BASE_SIZE - Typography::ROLE_DELTA,
          "queryTooltipTextMetricsImGui without ImGui context must fall back to default typography roles");

  TooltipTextMetrics mDef{};
  {
    struct ScopedTooltipImGui {
      UI::ImGuiContextData ctx_data{};
      ImGuiContext *ctx = nullptr;
      ScopedTooltipImGui() {
        ctx = ImGui::CreateContext();
        (void)UI::attachImGuiContextData(&ctx_data);
        ImGuiIO &io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(640.0f, 480.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.FontDefault = io.Fonts->AddFontDefault();
        unsigned char *pixels = nullptr;
        int w = 0, h = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
        ImGui::NewFrame();
      }
      ~ScopedTooltipImGui() {
        if (ctx) {
          ImGui::EndFrame();
          (void)UI::detachImGuiContextData(&ctx_data);
          ImGui::DestroyContext(ctx);
        }
      }
    } imguiGuard;

    Typography::setBaseSize(12.0f);
    const auto mMin = queryTooltipTextMetricsImGui();
    Typography::setBaseSize(15.0f);
    mDef = queryTooltipTextMetricsImGui();
    Typography::setBaseSize(20.0f);
    const auto mMax = queryTooltipTextMetricsImGui();
    Typography::setBaseSize(4.0f);
    const auto mClampLow = queryTooltipTextMetricsImGui();
    Typography::setBaseSize(40.0f);
    const auto mClampHigh = queryTooltipTextMetricsImGui();
    require(mMin.titleLineHeight == 12.0f && mMin.smallLineHeight == 10.0f &&
            mDef.titleLineHeight == 15.0f && mDef.smallLineHeight == 13.0f &&
            mMax.titleLineHeight == 20.0f && mMax.smallLineHeight == 18.0f &&
            mClampLow.titleLineHeight == 12.0f && mClampLow.smallLineHeight == 10.0f &&
            mClampHigh.titleLineHeight == 20.0f && mClampHigh.smallLineHeight == 18.0f,
            "queryTooltipTextMetricsImGui must follow 3-size Verdana roles (Body=Base, Small=Base-2)");
  }
  const auto lay64 = computeTooltipCardLayout(gCard, fixedMeasure, 1.0f, {64.0f, mDef});
  require(lay64.scale.tileScale > lay2.scale.tileScale &&
          lay64.headerSlot.w > lay2.headerSlot.w &&
          lay64.width > lay2.width && lay64.height > lay2.height,
          "Scaled 64px layout tile geometry must grow monotonically");
}

void testHoverDelayStateMachineAndAppSettings() {
  RawBrush a(100), b(200); PaletteTooltipCard card;
  require(!card.updateHoverTarget(&a, 0, 1.0, 500) && !card.updateHoverTarget(&a, 0, 1.4, 500) && !card.isShown() &&
              card.updateHoverTarget(&a, 0, 1.5, 500) && card.isShown() && near(static_cast<float>(card.shownElapsedMs(1.5)), 0.0f) &&
              card.updateHoverTarget(&a, 0, 2.3, 500) && near(static_cast<float>(card.shownElapsedMs(2.3)), 800.0f),
          "HoverDelay wait/show trigger or 800ms shownElapsedMs mismatch");
  card.onClick(&a);
  require(!card.isShown() && !card.updateHoverTarget(&a, 0, 5.0, 500) &&
              !card.updateHoverTarget(&b, 0, 5.1, 500) && card.updateHoverTarget(&b, 0, 5.6, 500),
          "onClick suppression or brush-switch reset failed");
  card.onWheel();
  require(!card.isShown() && !card.updateHoverTarget(&b, 0, 5.7, 500) &&
              card.updateHoverTarget(&a, 0, 6.0, 0),
          "onWheel reset or delayMs=0 immediate show failed");
  card.onListRebuilt();
  require(!card.isShown() && !card.updateHoverTarget(&a, 0, 6.1, 500),
          "onListRebuilt must clear state");

  AppSettings def;
  require(def.paletteTooltipTileSize == 32 && normalizePaletteTooltipTileSize(0) == 32 &&
              normalizePaletteTooltipTileSize(40) == 32 && normalizePaletteTooltipTileSize(128) == 32,
          "Default/invalid tooltip tile size normalization failed");
  for (int sz : AppSettings::PALETTE_TOOLTIP_TILE_SIZES)
    require(normalizePaletteTooltipTileSize(sz) == sz, "Valid tooltip tile size normalization failed");

  const auto tomlPath = makeTempPath("tme_tooltip_tile_size", ".toml"); ScopedTempFile tomlGuard(tomlPath);
  AppSettings saved; saved.paletteTooltipEnabled = false; saved.paletteTooltipDelayMs = 1200; saved.paletteTooltipTileSize = 64;
  ConfigService writeCfg, readCfg;
  writeCfg.setConfigPath(tomlPath); saved.saveToConfig(writeCfg); require(writeCfg.save(), "ConfigService::save failed");
  readCfg.setConfigPath(tomlPath); require(readCfg.load(), "ConfigService::load failed");
  AppSettings loaded; loaded.loadFromConfig(readCfg);
  require(!loaded.paletteTooltipEnabled && loaded.paletteTooltipDelayMs == 1200 && loaded.paletteTooltipTileSize == 64,
          "AppSettings palette tooltip TOML round-trip mismatch");
}

struct StubSpriteSource final : IO::ISpriteSource {
  std::unordered_map<uint32_t, IO::DecodedSprite> sprites;
  void add(uint32_t id, uint16_t w, uint16_t h) {
    IO::DecodedSprite s{.width = w, .height = h}; s.rgba_data.assign(static_cast<size_t>(w) * h * 4u, 255u);
    sprites[id] = std::move(s);
  }
  uint32_t getSpriteCount() const override { return static_cast<uint32_t>(sprites.size()); }
  uint32_t getSignature() const override { return 1u; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t id) const override {
    auto it = sprites.find(id); return it == sprites.end() ? std::pair<uint16_t, uint16_t>{32, 32} : std::pair{it->second.width, it->second.height};
  }
  std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t id) override {
    auto it = sprites.find(id); return it == sprites.end() ? std::nullopt : std::optional(it->second);
  }
};
void testSpriteGridSpan() {
  StubSpriteSource src; src.add(1, 32, 32); src.add(2, 64, 64); src.add(3, 64, 32); src.add(4, 32, 64);
  ItemType sparseDat; sparseDat.width = 2; sparseDat.height = 2; sparseDat.draw_offset_x = 8; sparseDat.draw_offset_y = 4; sparseDat.sprite_ids = {0, 0, 0, 1};
  const auto spSparse = UiSpriteFactory::queryItemSpriteGridSpan(&src, sparseDat);
  require(spSparse.spanX == 1 && spSparse.spanY == 1 && spSparse.offsetX == 40 && spSparse.offsetY == 36, "Sparse 2x2 .dat trim span/offset mismatch");
  ItemType pb64; pb64.width = 1; pb64.height = 1; pb64.draw_offset_x = 8; pb64.draw_offset_y = 8; pb64.sprite_ids = {2};
  const auto sp64 = UiSpriteFactory::queryItemSpriteGridSpan(&src, pb64);
  require(sp64.spanX == 2 && sp64.spanY == 2 && sp64.offsetX == 8 && sp64.offsetY == 8, "1x1 Protobuf 64x64 sprite span mismatch");
  ItemType pb64x32; pb64x32.width = 1; pb64x32.height = 1; pb64x32.sprite_ids = {3};
  ItemType pb32x64; pb32x64.width = 1; pb32x64.height = 1; pb32x64.sprite_ids = {4};
  const auto spW = UiSpriteFactory::queryItemSpriteGridSpan(&src, pb64x32), spH = UiSpriteFactory::queryItemSpriteGridSpan(&src, pb32x64);
  require(spW.spanX == 2 && spW.spanY == 1 && spH.spanX == 1 && spH.spanY == 2, "1x1 Protobuf 64x32 / 32x64 sprite span mismatch");
}

void testSealedCatalogTooltipAndTilesetRendererRegression() {
  auto isTooltipWindowActive = []() noexcept {
    ImGuiContext *g = ImGui::GetCurrentContext();
    if (!g) {
      return false;
    }
    for (ImGuiWindow *w : g->Windows) {
      if (w && (w->Flags & ImGuiWindowFlags_Tooltip) != 0 &&
          w->LastFrameActive == g->FrameCount) {
        return true;
      }
    }
    return false;
  };

  ClientDataService cd;
  ItemType grass;
  grass.server_id = 4526u;
  grass.client_id = 106u;
  grass.group = ItemGroup::Ground;
  grass.name = "grass";
  grass.sprite_ids = {1u};
  ItemType lamp;
  lamp.server_id = 1740u;
  lamp.client_id = 2500u;
  lamp.name = "lamp";
  lamp.flags = ItemFlag::HookSouth;
  lamp.sprite_ids = {2u};
  cd.setItems({grass, lamp});
  cd.sealCatalog();
  require(cd.getItemDefinitionStore().isCatalogSealed(),
          "ClientDataService catalog must be sealed for Issue #42 regression");

  BrushRegistry registry;
  registry.setClientDataService(&cd);
  RawBrush rawGrass(4526u, cd.getItemTypeByServerId(4526u));
  registry.registerExternalBrush(&rawGrass);

  Domain::Tileset::Tileset ts("SealedRegression");
  ts.addBrushId(registry.getBrushId(&rawGrass));

  PaletteGridModel model;
  PaletteGridInputs inputs;
  inputs.tileset = &ts;
  inputs.currentPaletteName = "RAW";
  inputs.brushRegistry = &registry;
  inputs.clientData = &cd;
  require(model.sync(inputs), "PaletteGridModel sync failed for sealed tooltip test");

  AppSettings settings;
  settings.paletteViewMode = PaletteViewMode::List;
  settings.paletteTooltipEnabled = true;
  settings.paletteTooltipDelayMs = 0;

  TestHarness::ScopedHeadlessImGui imgui(ImVec2(640.0f, 480.0f));

  // Direct PaletteTooltipCard::renderTooltip() for brush and rawItemId modes.
  PaletteTooltipCard directCard;
  TestHarness::runImGuiFrame([&] {
    directCard.renderTooltip(PaletteTooltipRenderParams{
        .brush = &rawGrass,
        .brushRegistry = &registry,
        .clientData = &cd,
        .tileSize = 32,
        .nowSeconds = 1.0,
    });
  });
  require(isTooltipWindowActive() &&
              cd.getItemDefinitionStore().isCatalogSealed(),
          "Direct PaletteTooltipCard::renderTooltip(brush) must work on sealed catalog");

  TestHarness::runImGuiFrame([&] {
    directCard.renderTooltip(PaletteTooltipRenderParams{
        .rawItemId = 4526u,
        .brushRegistry = &registry,
        .clientData = &cd,
        .tileSize = 32,
        .nowSeconds = 2.0,
    });
  });
  require(isTooltipWindowActive() &&
              cd.getItemDefinitionStore().isCatalogSealed(),
          "Direct PaletteTooltipCard::renderTooltip(rawItemId) must work on sealed catalog");

  // Real TilesetGridCellRenderer::render() (exact Issue #42 crash stack trace).
  TilesetGridCellRenderer renderer;
  const TilesetGridRenderContext renderCtx{
      .model = &model,
      .currentTileset = &ts,
      .brushRegistry = &registry,
      .clientData = &cd,
      .settings = &settings,
  };
  auto renderListFrame = [&](ImVec2 mousePos) {
    ImGui::GetIO().MousePos = mousePos;
    TestHarness::runImGuiFrame([&] {
      ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(ImVec2(320.0f, 200.0f), ImGuiCond_Always);
      if (ImGui::Begin("SealedTilesetTooltipTest", nullptr,
                       ImGuiWindowFlags_NoDecoration)) {
        (void)renderer.render(renderCtx);
      }
      ImGui::End();
    });
  };
  renderListFrame(ImVec2(80.0f, 28.0f));
  renderListFrame(ImVec2(80.0f, 28.0f));
  require(isTooltipWindowActive() &&
              cd.getItemDefinitionStore().isCatalogSealed(),
          "TilesetGridCellRenderer::render() hover tooltip must activate on sealed catalog");
}

} // namespace

TME_TEST_MAIN(PaletteTooltipModelTests) try {
  testSubtitlesAndDurations();
  testFlagsTonesCapsAndProperties();
  testDecayGraphAndNegativeXmlOverride();
  testAllNineRightColumnGrids();
  testCollectorCreatureRawAndBadges();
  testLayoutEngineInvariants();
  testHoverDelayStateMachineAndAppSettings();
  testSpriteGridSpan();
  testSealedCatalogTooltipAndTilesetRendererRegression();
  std::cout << "PaletteTooltipModelTests PASSED\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << "PaletteTooltipModelTests FAILED: " << e.what() << '\n';
  return 1;
}
