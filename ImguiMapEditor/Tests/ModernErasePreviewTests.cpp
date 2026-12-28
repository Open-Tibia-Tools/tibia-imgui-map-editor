#include "Application/Selection/WysiwygPreviewSilhouetteBuilder.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Core/HighlightSettings.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "IO/ISpriteSource.h"
#include "Presentation/Overlays/PreviewOverlay.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/Preview/CreaturePreviewProvider.h"
#include "Services/Preview/DoodadBrushPreviewProvider.h"
#include "Services/Preview/PreviewTileOverrideProvider.h"
#include "Services/Preview/RawBrushPreviewProvider.h"
#include "Services/Preview/ZoneBrushPreviewProvider.h"
#include "Services/ViewSettings.h"
#include "Tests/MockSpriteSource.h"
#include "Tests/SilhouetteTestHelpers.h"
#include "Tests/TestImGuiHarness.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <imgui.h>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using AppLogic::PreviewAlertKind;
using AppLogic::UnifiedMaskData;
using AppLogic::WysiwygPreviewSilhouetteBuilder;
using AppLogic::WysiwygPreviewSilhouetteRequest;
using AppLogic::WysiwygPreviewSilhouetteResult;
using Core::HighlightMode;
using Core::HighlightSettings;
using Domain::ChunkedMap;
using Domain::Creature;
using Domain::Item;
using Domain::ItemDefinition;
using Domain::ItemGroup;
using Domain::Position;
using Presentation::PreviewOverlay;
using Presentation::PreviewRenderRequest;
using Services::BrushSettingsService;
using Services::ClientDataService;
using Services::SpriteManager;
using Services::ViewSettings;
using Services::Preview::AutoborderBrushPreviewProvider;
using Services::Preview::CreaturePreviewProvider;
using Services::Preview::DoodadBrushPreviewProvider;
using Services::Preview::PreviewItemRole;
using Services::Preview::PreviewStyle;
using Services::Preview::PreviewTileData;
using Services::Preview::PreviewTileOverrideProvider;
using Services::Preview::RawBrushPreviewProvider;
using Services::Preview::ZoneBrushPreviewProvider;
using TestSupport::countMaskBits;
using TestSupport::makeItem;
using TestSupport::makeSimpleDef;
using TestSupport::MockSpriteSource;
using TestSupport::require;

struct DrawListStats {
  int washRectCount = 0;          // Filled rects with min(w, h) >= 24px
  int unified3x3StrokeCount = 0;  // Thin lines spanning ~96px (3 tiles)
  int smallTileEdgeStrokeCount = 0; // Thin lines spanning ~32px (1 tile)
};

// Inspects quads emitted into an ImDrawList (each AddRectFilled / AddLine
// writes 2 triangles = 6 indices; bounding box distinguishes filled washes from
// perimeter line strokes).
DrawListStats inspectDrawList(const ImDrawList &dl, int startIdx = 0) {
  DrawListStats s{};
  const int idxCount = dl.IdxBuffer.Size;
  for (int i = startIdx; i + 5 < idxCount; i += 6) {
    float minX = std::numeric_limits<float>::max();
    float minY = std::numeric_limits<float>::max();
    float maxX = std::numeric_limits<float>::lowest();
    float maxY = std::numeric_limits<float>::lowest();
    for (int k = 0; k < 6; ++k) {
      const ImVec2 p = dl.VtxBuffer[dl.IdxBuffer[i + k]].pos;
      minX = std::min(minX, p.x);
      minY = std::min(minY, p.y);
      maxX = std::max(maxX, p.x);
      maxY = std::max(maxY, p.y);
    }
    const float w = maxX - minX;
    const float h = maxY - minY;
    const float shortSide = std::min(w, h);
    const float longSide = std::max(w, h);
    if (shortSide >= 24.0f) {
      ++s.washRectCount;
    } else if (longSide >= 88.0f && longSide <= 104.0f) {
      ++s.unified3x3StrokeCount;
    } else if (longSide >= 24.0f && longSide <= 40.0f) {
      ++s.smallTileEdgeStrokeCount;
    }
  }
  return s;
}

DrawListStats renderOverlayAndInspect(
    const std::vector<PreviewTileData> &tiles, const Position &anchor,
    ClientDataService &cd, const ChunkedMap &map,
    const PreviewTileOverrideProvider *overrides, HighlightMode mode,
    Rendering::OverlaySpriteCache *spriteCache) {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(640.0f, 480.0f));
  DrawListStats stats{};
  TestHarness::runImGuiFrame([&]() {
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    dl->Flags &= ~(ImDrawListFlags_AntiAliasedLines |
                   ImDrawListFlags_AntiAliasedLinesUseTex |
                   ImDrawListFlags_AntiAliasedFill);
    const int baseIdx = dl->IdxBuffer.Size;
    HighlightSettings hs{};
    hs.mode = mode;
    hs.modern_pulse = false;
    PreviewOverlay overlay;
    PreviewRenderRequest req{};
    req.drawList = dl;
    req.clientData = &cd;
    req.spriteCache = spriteCache;
    req.tiles = &tiles;
    req.anchorWorldPos = anchor;
    req.cameraPos =
        glm::vec2(static_cast<float>(anchor.x), static_cast<float>(anchor.y));
    req.viewportPos = glm::vec2(0.0f, 0.0f);
    req.viewportSize = glm::vec2(640.0f, 480.0f);
    req.zoom = 1.0f;
    req.style = PreviewStyle::Ghost;
    req.map = &map;
    req.currentFloor = static_cast<int>(anchor.z);
    req.previewRevision = 1u;
    req.providerId = 1u;
    req.highlightSettings = &hs;
    req.previewTileOverrides = overrides;
    overlay.render(req);
    stats = inspectDrawList(*dl, baseIdx);
  });
  return stats;
}

// Test 1: Doodad + Ctrl mixed 3x3 (1 matching bush + 1 unmatched pebble + 7 empty).
void testDoodadCtrlMixed3x3EraseFootprint() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(1001);                  // Grass ground
  src->addRect(2001, 8, 8, 24, 24);     // Matching bush (16x16 = 256px)
  src->addRect(2002, 12, 12, 20, 20);   // Unmatched pebble
  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(1001) && sm.ensureAlphaMaskLoaded(2001) &&
              sm.ensureAlphaMaskLoaded(2002),
          "preload doodad erase masks failed");

  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeSimpleDef(100, ItemGroup::Ground, 1001),
      makeSimpleDef(201, ItemGroup::None, 2001),
      makeSimpleDef(202, ItemGroup::None, 2002),
  });

  Brushes::BrushRegistry reg;
  reg.setClientDataService(&cd);
  auto bushBrush = std::make_unique<Brushes::DoodadBrush>("bush", 201, reg, true);
  {
    Brushes::DoodadAlternative alt;
    alt.addSingleItem({201u, 10u, std::nullopt});
    bushBrush->addAlternative(std::move(alt));
  }
  auto *bushPtr = bushBrush.get();
  reg.addBrush(std::move(bushBrush));

  auto pebbleBrush = std::make_unique<Brushes::DoodadBrush>("pebble", 202, reg, true);
  {
    Brushes::DoodadAlternative alt;
    alt.addSingleItem({202u, 10u, std::nullopt});
    pebbleBrush->addAlternative(std::move(alt));
  }
  reg.addBrush(std::move(pebbleBrush));

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position anchor{10, 10, 7};
  const Position bushPos{9, 10, 7};
  const Position pebblePos{11, 10, 7};
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      map.getOrCreateTile({anchor.x + dx, anchor.y + dy, 7})
          ->setGround(makeItem(cd, 100));
    }
  }
  map.getTile(bushPos)->addItemDirect(makeItem(cd, 201));
  map.getTile(pebblePos)->addItemDirect(makeItem(cd, 202));

  BrushSettingsService bsettings;
  bsettings.setStandardSize(1); // 3x3 square
  bsettings.setBrushShape(Services::BrushShape::Square);
  bsettings.setDoodadBrushEraseLike(true);

  DoodadBrushPreviewProvider preview(*bushPtr, &bsettings, &map);
  preview.updateCursorPosition(anchor);
  preview.updateModifiers(Brushes::Modifiers::Ctrl);
  const auto &tiles = preview.getTiles();
  require(tiles.size() == 9u, "3x3 Doodad + Ctrl must emit 9 tiles");
  for (const auto &t : tiles) {
    require(t.is_erase_footprint, "every Doodad + Ctrl tile must set is_erase_footprint");
  }

  PreviewTileOverrideProvider overrides;
  require(overrides.rebuild(map, &cd, tiles, anchor, false, 1u, 1u, map.getRevision()),
          "Doodad + Ctrl override rebuild failed");
  const auto *bushRoles = overrides.findTileRoles(bushPos);
  const auto bushView = overrides.resolveOverride(bushPos.x, bushPos.y, bushPos.z);
  require(bushRoles != nullptr && !bushRoles->is_invalid && !bushView.tint_invalid &&
              bushRoles->has_alert_target && bushView.isItemDoomed(0u),
          "matching bush tile must clear tint_invalid and flag Doomed alert");
  require(overrides.findTileRoles(pebblePos) == nullptr &&
              overrides.findTileRoles(anchor) == nullptr,
          "unmatched pebble and empty tiles must have 0 override alerts");

  // Modern WYSIWYG silhouette: exact 256px bush outline, 0 alerts on pebble/empty.
  ViewSettings vs;
  WysiwygPreviewSilhouetteRequest silReq{.map = &map, .preview_overrides = &overrides,
                                         .client_data = &cd, .sprite_manager = &sm,
                                         .view_settings = &vs, .active_floor = 7};
  WysiwygPreviewSilhouetteResult silOut;
  WysiwygPreviewSilhouetteBuilder::build(silReq, silOut);
  size_t aVis = 0, aOcc = 0;
  countMaskBits(silOut.alert.mask, aVis, aOcc);
  require(!silOut.has_primary && silOut.has_alert &&
              silOut.alert_kind == PreviewAlertKind::DoomedEntities &&
              aVis == 256u && aOcc == 0u,
          "Doodad + Ctrl bush must produce 256px outline-only Doomed silhouette");

  // PreviewOverlay::render in Modern mode (Pass 2 only: spriteManager=nullptr):
  // 0 wash rects, 0 internal 32px Swiss-cheese boxes, 1 unified 3x3 outer frame (8 strokes: 4 halo + 4 core).
  const auto modernStats = renderOverlayAndInspect(
      tiles, anchor, cd, map, &overrides, HighlightMode::Modern, nullptr);
  require(modernStats.washRectCount == 0 && modernStats.smallTileEdgeStrokeCount == 0 &&
              modernStats.unified3x3StrokeCount == 8,
          "Modern Doodad + Ctrl must emit 0 washes, 0 Swiss-cheese boxes, and 1 unified 3x3 frame (wash=" +
              std::to_string(modernStats.washRectCount) + ", small=" +
              std::to_string(modernStats.smallTileEdgeStrokeCount) + ", big=" +
              std::to_string(modernStats.unified3x3StrokeCount) + ")");

  // Classic mode still draws its washes and edges untouched (strip sprite items
  // on the headless copy so Pass 1 does not invoke OpenGL texture uploads).
  std::vector<PreviewTileData> classicTiles = tiles;
  for (auto &t : classicTiles) t.items.clear();
  Rendering::OverlaySpriteCache dummyCache(std::shared_ptr<IO::ISpriteSource>{});
  const auto classicStats = renderOverlayAndInspect(
      classicTiles, anchor, cd, map, nullptr, HighlightMode::Classic, &dummyCache);
  require(classicStats.washRectCount > 0 &&
              (classicStats.smallTileEdgeStrokeCount > 0 ||
               classicStats.unified3x3StrokeCount > 0),
          "Classic Doodad + Ctrl must preserve wash rects and edge borders");
}

// Test 2: Raw + Ctrl populates removed_items (items strictly surviving), sets
// is_erase_footprint, and yields non-box sprite silhouette in WYSIWYG builder.
void testRawCtrlEraseRemovedItemsAndSpriteSilhouette() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(1001);                // Grass ground
  src->addRect(2003, 10, 6, 22, 26);  // 12x20 = 240px Raw item (non-box!)
  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(1001) && sm.ensureAlphaMaskLoaded(2003),
          "preload Raw erase masks failed");

  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeSimpleDef(100, ItemGroup::Ground, 1001),
      makeSimpleDef(203, ItemGroup::None, 2003),
  });

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position anchor{15, 15, 7};
  auto *tile = map.getOrCreateTile(anchor);
  tile->setGround(makeItem(cd, 100));
  tile->addItemDirect(makeItem(cd, 203));

  BrushSettingsService bsettings;
  bsettings.setStandardSize(0);
  RawBrushPreviewProvider preview(203u, 0u, &bsettings, &map, nullptr, &cd);
  preview.updateCursorPosition(anchor);
  preview.updateModifiers(Brushes::Modifiers::Ctrl);
  const auto &tiles = preview.getTiles();
  require(tiles.size() == 1u && tiles[0].is_erase_footprint &&
              tiles[0].is_erase_preview && tiles[0].items.size() == 1u &&
              tiles[0].items[0].itemId == 100u &&
              tiles[0].items[0].role == PreviewItemRole::Surviving &&
              tiles[0].removed_items.size() == 1u &&
              tiles[0].removed_items[0].itemId == 203u &&
              tiles[0].removed_items[0].role == PreviewItemRole::Doomed,
          "Raw + Ctrl must keep surviving items in items[] and emit matched item in removed_items[]");

  PreviewTileOverrideProvider overrides;
  require(overrides.rebuild(map, &cd, tiles, anchor, false, 1u, 2u, map.getRevision()),
          "Raw + Ctrl override rebuild failed");
  ViewSettings vs;
  WysiwygPreviewSilhouetteRequest silReq{.map = &map, .preview_overrides = &overrides,
                                         .client_data = &cd, .sprite_manager = &sm,
                                         .view_settings = &vs, .active_floor = 7};
  WysiwygPreviewSilhouetteResult silOut;
  WysiwygPreviewSilhouetteBuilder::build(silReq, silOut);
  size_t aVis = 0, aOcc = 0;
  countMaskBits(silOut.alert.mask, aVis, aOcc);
  require(!silOut.has_primary && silOut.has_alert &&
              silOut.alert_kind == PreviewAlertKind::DoomedEntities &&
              aVis == 240u && aOcc == 0u,
          "Raw + Ctrl must trace exact 240px sprite silhouette instead of 1024px 32x32 box (vis=" +
              std::to_string(aVis) + ")");
}

// Test 3: Creature + Ctrl & Autoborder/Eraser + Ctrl tag is_erase_footprint &
// clear tint_invalid; semantic ZoneBrush keeps is_erase_footprint == false and
// preserves semantic wash in Modern mode.
void testCreatureEraserAndSemanticZoneSeparation() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(1001);
  src->addRect(2004, 8, 8, 24, 24);
  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(1001) && sm.ensureAlphaMaskLoaded(2004),
          "preload test 3 masks failed");

  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeSimpleDef(100, ItemGroup::Ground, 1001),
      makeSimpleDef(204, ItemGroup::None, 2004),
  });

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position anchor{20, 20, 7};
  auto *tile = map.getOrCreateTile(anchor);
  tile->setGround(makeItem(cd, 100));
  tile->addItemDirect(makeItem(cd, 204));
  auto orc = std::make_unique<Creature>("Orc", 60, 2, false);
  orc->setPosition(anchor);
  tile->setCreature(std::move(orc));

  BrushSettingsService bsettings;
  bsettings.setStandardSize(1); // 3x3
  bsettings.setBrushShape(Services::BrushShape::Square);

  // 3a) Creature + Ctrl
  Brushes::CreatureBrush crBrush("Orc", Domain::Outfit{}, false);
  CreaturePreviewProvider crPrev("Orc", &bsettings, 2u, &crBrush, &map);
  crPrev.updateCursorPosition(anchor);
  crPrev.updateModifiers(Brushes::Modifiers::Ctrl);
  const auto &crTiles = crPrev.getTiles();
  require(crTiles.size() == 1u && crTiles[0].is_erase_footprint &&
              crTiles[0].creature_role == PreviewItemRole::Doomed,
          "Creature + Ctrl must set is_erase_footprint and Doomed creature role");
  PreviewTileOverrideProvider crOverrides;
  require(crOverrides.rebuild(map, &cd, crTiles, anchor, false, 1u, 3u, map.getRevision()),
          "Creature + Ctrl override rebuild failed");
  const auto *crRoles = crOverrides.findTileRoles(anchor);
  const auto crView = crOverrides.resolveOverride(anchor.x, anchor.y, anchor.z);
  require(crRoles && !crRoles->is_invalid && !crView.tint_invalid &&
              crRoles->has_alert_target && crView.creature_doomed,
          "Creature + Ctrl must clear tint_invalid while flagging Doomed creature");

  // 3b) EraserBrush via AutoborderBrushPreviewProvider (both autoborder on & off)
  Brushes::BrushRegistry reg;
  reg.setClientDataService(&cd);
  Brushes::EraserBrush eraser;
  bsettings.setAutoBorder(false);
  AutoborderBrushPreviewProvider eraserOff(&eraser, &bsettings, &map, &reg, &cd);
  eraserOff.updateCursorPosition(anchor);
  require(eraserOff.getTiles().size() == 9u, "Eraser 3x3 must emit 9 tiles");
  for (const auto &t : eraserOff.getTiles()) {
    require(t.is_erase_footprint, "Eraser (autoborder off) must set is_erase_footprint");
  }
  bsettings.setAutoBorder(true);
  AutoborderBrushPreviewProvider eraserOn(&eraser, &bsettings, &map, &reg, &cd);
  eraserOn.updateCursorPosition(anchor);
  require(eraserOn.getTiles().size() == 9u, "Eraser 3x3 (autoborder on) must emit 9 tiles");
  for (const auto &t : eraserOn.getTiles()) {
    require(t.is_erase_footprint, "Eraser (autoborder on) must set is_erase_footprint");
  }

  // 3c) Semantic ZoneBrush keeps is_erase_footprint == false and preserves Modern wash.
  ZoneBrushPreviewProvider zonePrev(0x8038D9FFu, &bsettings, false,
                                    Core::TileIndicatorType::None, nullptr, &map);
  zonePrev.updateCursorPosition(anchor);
  const auto &zoneTiles = zonePrev.getTiles();
  require(zoneTiles.size() == 9u, "ZoneBrush 3x3 must emit 9 tiles");
  for (const auto &t : zoneTiles) {
    require(!t.is_erase_footprint && t.zone_color != 0u,
            "ZoneBrush tiles must keep is_erase_footprint == false");
  }
  Rendering::OverlaySpriteCache dummyCache(std::shared_ptr<IO::ISpriteSource>{});
  const auto zoneStats = renderOverlayAndInspect(
      zoneTiles, anchor, cd, map, nullptr, HighlightMode::Modern, &dummyCache);
  require(zoneStats.washRectCount > 0 && zoneStats.unified3x3StrokeCount == 8,
          "Modern semantic ZoneBrush must preserve its wash fill and outer perimeter");
}

} // namespace

int main() {
  try {
    testDoodadCtrlMixed3x3EraseFootprint();
    testRawCtrlEraseRemovedItemsAndSpriteSilhouette();
    testCreatureEraserAndSemanticZoneSeparation();
    std::cout << "ModernErasePreviewTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "ModernErasePreviewTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
