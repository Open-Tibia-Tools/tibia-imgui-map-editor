#pragma once

#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ItemType.h"
#include "Domain/Palette/Palette.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "IO/ISpriteSource.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/TechnicalItemRegistry.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Helpers/AllItemsModel.h"
#include "UI/Windows/Palettes/AllItemsPaletteView.h"
#include "UI/Widgets/PaletteTooltipCard.h"
#include "UI/Windows/PaletteWindowManager.h"

#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace MapEditor::UI {

struct AllItemsPaletteViewTestAccess {
  static bool isHideEmptyItems(const AllItemsPaletteView &view,
                               const HardcodedPaletteContext &ctx) noexcept {
    return view.effectiveHideEmpty(ctx);
  }
  static bool isHideEmptyItems(const AllItemsPaletteView &view,
                               const Services::AppSettings &settings) noexcept {
    return view.effectiveHideEmpty(settings);
  }
  static bool
  hasTransientShowEmptyOverride(const AllItemsPaletteView &view) noexcept {
    return view.transientShowEmptyOverride_;
  }
  static std::optional<uint16_t>
  pendingScrollServerId(const AllItemsPaletteView &view) noexcept {
    return view.pendingScrollServerId_;
  }
  static bool isTooltipShown(const AllItemsPaletteView &view) noexcept {
    return view.tooltipCard_.isShown();
  }
  static std::string listDisplayNameFor(const AllItemsPaletteView &view,
                                        uint16_t serverId) {
    for (const auto &entry : view.allItems_) {
      if (entry.serverId == serverId) {
        return entry.listDisplayName;
      }
    }
    return {};
  }
  static void rebuildSource(AllItemsPaletteView &view,
                            const HardcodedPaletteContext &ctx) {
    view.rebuildSourceIfNeeded(ctx);
  }
  static void drainPendingSpriteChecks(AllItemsPaletteView &view,
                                       IO::ISpriteSource *spriteSource,
                                       double budgetMs = 1000.0) {
    view.drainPendingSpriteChecks(spriteSource, budgetMs);
  }
  static void rebuildFiltered(AllItemsPaletteView &view,
                              const Services::AppSettings &settings) {
    view.rebuildFiltered(settings);
  }
  static size_t allCount(const AllItemsPaletteView &view) noexcept {
    return view.allItems_.size();
  }
  static size_t emptyCount(const AllItemsPaletteView &view) noexcept {
    return view.emptyPlaceholderCount_;
  }
  static size_t pendingSpriteCheckCount(const AllItemsPaletteView &view) noexcept {
    return view.pendingSpriteChecks_.size() - view.pendingSpriteCheckCursor_;
  }
  static size_t spriteVisibleCacheSize(const AllItemsPaletteView &view) noexcept {
    return view.spriteVisibleCache_.size();
  }
  static uint64_t sourceRebuildCount(const AllItemsPaletteView &view) noexcept {
    return view.sourceRebuildCount_;
  }
  static std::vector<uint16_t>
  filteredServerIds(const AllItemsPaletteView &view) {
    std::vector<uint16_t> ids;
    ids.reserve(view.filteredIndices_.size());
    for (const size_t idx : view.filteredIndices_) {
      ids.push_back(view.allItems_[idx].serverId);
    }
    return ids;
  }
  static std::vector<uint16_t> allServerIds(const AllItemsPaletteView &view) {
    std::vector<uint16_t> ids;
    ids.reserve(view.allItems_.size());
    for (const auto &entry : view.allItems_) {
      ids.push_back(entry.serverId);
    }
    return ids;
  }
};

} // namespace MapEditor::UI

namespace AllItemsTestUtil {

using namespace MapEditor;

inline void requireCheck(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

class MockSpriteSource final : public IO::ISpriteSource {
public:
  std::unordered_set<uint32_t> visibleSprites;
  mutable size_t queryCount = 0;

  [[nodiscard]] uint32_t getSpriteCount() const override { return 100000u; }
  [[nodiscard]] uint32_t getSignature() const override { return 0u; }
  [[nodiscard]] bool isTransparent() const override { return true; }
  [[nodiscard]] std::pair<uint16_t, uint16_t>
  getSpriteDimensions(uint32_t) const override {
    return {32u, 32u};
  }
  [[nodiscard]] std::optional<IO::DecodedSprite>
  loadDecodedSprite(uint32_t sprite_id) override {
    ++queryCount;
    IO::DecodedSprite spr;
    spr.width = 32u;
    spr.height = 32u;
    spr.rgba_data.assign(32u * 32u * 4u, 0u);
    if (visibleSprites.contains(sprite_id)) {
      spr.rgba_data[0] = 255u;
      spr.rgba_data[3] = 255u;
    }
    return spr;
  }
};

inline Domain::ItemType makeBareItem(uint32_t sid, uint32_t cid,
                                     std::vector<uint32_t> sprites = {0u}) {
  Domain::ItemType it;
  it.server_id = sid;
  it.client_id = cid;
  it.group = Domain::ItemGroup::None;
  it.flags = Domain::ItemFlag::Moveable;
  it.sprite_ids = std::move(sprites);
  return it;
}

inline bool isResolvedEmptyPlaceholder(
    const Domain::ItemType &item, const Services::ClientDataService *clientData,
    const Services::TechnicalItemRegistry *techReg,
    const Brushes::BrushRegistry *brushReg, IO::ISpriteSource *spriteSource,
    std::unordered_map<uint32_t, bool> &visCache) {
  const auto state =
      UI::classifyEmptyPlaceholderMetadata(item, clientData, techReg, brushReg);
  if (state == UI::EmptyPlaceholderState::NotEmpty) {
    return false;
  }
  if (state == UI::EmptyPlaceholderState::Empty) {
    return true;
  }
  return !UI::hasAnyVisibleSprite(item, spriteSource, visCache);
}

inline void testAllItemsHardFilterAndPlaceholderClassification() {
  // 1) Hard eligibility filter: server_id in [100, 65535], client_id > 0, non-deprecated
  for (const uint32_t badSid : {0u, 1u, 80u, 89u, 99u, 70000u}) {
    const auto it = makeBareItem(badSid, 100u);
    requireCheck(!UI::isAllItemsCatalogCandidate(it),
                 "Expected server_id=" + std::to_string(badSid) +
                     " to be rejected by All items hard filter");
  }
  {
    const auto noCid = makeBareItem(100u, 0u);
    requireCheck(!UI::isAllItemsCatalogCandidate(noCid),
                 "client_id == 0 must be rejected");
    auto dep = makeBareItem(100u, 100u);
    dep.group = Domain::ItemGroup::Deprecated;
    requireCheck(!UI::isAllItemsCatalogCandidate(dep),
                 "ItemGroup::Deprecated must be rejected");
    auto chg = makeBareItem(100u, 100u);
    chg.group = Domain::ItemGroup::Charges;
    requireCheck(UI::isAllItemsCatalogCandidate(chg),
                 "ItemGroup::Charges (e.g. TFS 8.0 runes) must pass catalog filter");
    const auto ok = makeBareItem(100u, 100u);
    requireCheck(UI::isAllItemsCatalogCandidate(ok),
                 "Valid item 100 must pass hard filter");
  }

  // 2) Placeholder classification with mock sprite source
  MockSpriteSource mockSprites;
  mockSprites.visibleSprites.insert(10u);

  Services::ClientDataService otbClient; // defaults to ItemDataSource::OTB
  Services::TechnicalItemRegistry techReg;
  Brushes::BrushRegistry brushReg;
  std::unordered_map<uint32_t, bool> visCache;

  // Bare items with empty / zero sprites resolve immediately as Empty (0 sprite I/O)
  const auto zeroSprite = makeBareItem(15653u, 14260u, {0u});
  requireCheck(UI::classifyEmptyPlaceholderMetadata(
                   zeroSprite, &otbClient, &techReg, &brushReg) ==
                   UI::EmptyPlaceholderState::Empty,
               "Bare Moveable item with sprite 0 must resolve immediately as Empty");

  const auto emptySprites = makeBareItem(15654u, 14261u, {});
  requireCheck(UI::classifyEmptyPlaceholderMetadata(
                   emptySprites, &otbClient, &techReg, &brushReg) ==
                   UI::EmptyPlaceholderState::Empty,
               "Bare Moveable item with empty sprite_ids must resolve immediately as Empty");

  // Bare item with all-transparent non-zero sprite resolves as PendingSpriteCheck -> empty
  const auto transparentSprite = makeBareItem(15655u, 14262u, {20u});
  requireCheck(UI::classifyEmptyPlaceholderMetadata(
                   transparentSprite, &otbClient, &techReg, &brushReg) ==
                   UI::EmptyPlaceholderState::PendingSpriteCheck,
               "Bare item with non-zero sprite ID must request sprite check");
  requireCheck(isResolvedEmptyPlaceholder(transparentSprite, &otbClient,
                                          &techReg, &brushReg, &mockSprites,
                                          visCache),
               "Bare Moveable item with all-transparent sprite must be empty placeholder");

  // RawBrush (whether hover-created or loaded from tilesets/raw/Blank.xml) must NOT exempt!
  (void)brushReg.getOrCreateRAWBrush(15653u);
  (void)brushReg.getOrCreateRAWBrush(15655u);
  requireCheck(isResolvedEmptyPlaceholder(zeroSprite, &otbClient, &techReg,
                                          &brushReg, &mockSprites, visCache),
               "RawBrush binding (e.g., Blank.xml or hover) must not exempt empty placeholder");
  requireCheck(isResolvedEmptyPlaceholder(transparentSprite, &otbClient,
                                          &techReg, &brushReg, &mockSprites,
                                          visCache),
               "RawBrush binding must not exempt blank-sprite placeholder");

  // DAT-only auto-name ("Item <id>") and 1310 "(Blank)" xml_loaded entry => still placeholder
  auto datAutoName = makeBareItem(15656u, 15656u, {20u});
  datAutoName.name = "Item 15656";
  requireCheck(isResolvedEmptyPlaceholder(datAutoName, &otbClient, &techReg,
                                          &brushReg, &mockSprites, visCache),
               "Auto-synthesized 'Item <id>' name must not prevent placeholder classification");

  auto blank1310 = makeBareItem(15657u, 14264u, {20u});
  blank1310.xml_loaded = true;
  blank1310.name.clear();
  blank1310.editor_suffix = " (Blank)";
  requireCheck(isResolvedEmptyPlaceholder(blank1310, &otbClient, &techReg,
                                          &brushReg, &mockSprites, visCache),
               "1310-style xml_loaded blank entry must still be classified as placeholder");

  // Visible sprite (including multi-sprite {0, 20, 10}) => NOT placeholder
  const auto visibleItem = makeBareItem(15000u, 13526u, {10u});
  requireCheck(!isResolvedEmptyPlaceholder(visibleItem, &otbClient, &techReg,
                                           &brushReg, &mockSprites, visCache),
               "Item with visible sprite must not be placeholder");

  const auto multiSprite = makeBareItem(15001u, 13527u, {0u, 20u, 10u});
  requireCheck(!isResolvedEmptyPlaceholder(multiSprite, &otbClient, &techReg,
                                           &brushReg, &mockSprites, visCache),
               "Multi-sprite item with visible secondary sprite must not be placeholder");

  // Technical items (OTB mode: hasOtb=true) => NEVER placeholder
  for (const auto [sid, cid] : std::vector<std::pair<uint32_t, uint32_t>>{
           {459u, 469u}, {460u, 470u}, {1548u, 2187u}, {39092u, 39092u}}) {
    const auto techItem = makeBareItem(sid, cid, {20u});
    requireCheck(!isResolvedEmptyPlaceholder(techItem, &otbClient, &techReg,
                                             &brushReg, &mockSprites, visCache),
                 "Technical item " + std::to_string(sid) +
                     " must never be hidden as placeholder (OTB mode)");
  }

  // Technical items under hasOtb == false (Protobuf / client-ID mode: nullptr clientData
  // makes resolveItemIndicator evaluate hasOtb=false and match strictly by client_id)
  {
    const auto protoInvWall = makeBareItem(50000u, 2187u, {20u});
    requireCheck(UI::classifyEmptyPlaceholderMetadata(
                     protoInvWall, nullptr, &techReg, &brushReg) ==
                     UI::EmptyPlaceholderState::NotEmpty,
                 "Protobuf/hasOtb=false invisible wall CID 2187 must be NotEmpty");
    const auto protoPrimalLight = makeBareItem(39092u, 39092u, {20u});
    requireCheck(UI::classifyEmptyPlaceholderMetadata(
                     protoPrimalLight, nullptr, &techReg, &brushReg) ==
                     UI::EmptyPlaceholderState::NotEmpty,
                 "Protobuf/hasOtb=false primal light CID 39092 must be NotEmpty");
    // Under hasOtb=false, OTB server_id 1548 with unrelated client_id 9999 must NOT match
    const auto nonTechProto = makeBareItem(1548u, 9999u, {20u});
    requireCheck(UI::classifyEmptyPlaceholderMetadata(
                     nonTechProto, nullptr, &techReg, &brushReg) ==
                     UI::EmptyPlaceholderState::PendingSpriteCheck,
                 "Protobuf/hasOtb=false must classify by client_id rather than OTB server_id");
  }

  // Meaningful flags, light, minimap, group, or real XML name => NOT placeholder
  for (const Domain::ItemFlag flag : {
           Domain::ItemFlag::Unpassable, Domain::ItemFlag::BlockPathfinder,
           Domain::ItemFlag::FloorChange, Domain::ItemFlag::Animation,
           Domain::ItemFlag::IgnoreLook, Domain::ItemFlag::AlwaysOnBottom}) {
    auto flagged = makeBareItem(16000u, 15000u, {20u});
    flagged.flags = flagged.flags | flag;
    requireCheck(!isResolvedEmptyPlaceholder(flagged, &otbClient, &techReg,
                                             &brushReg, &mockSprites, visCache),
                 "Invisible item with meaningful flag must not be hidden");
  }
  {
    auto lit = makeBareItem(6494u, 6493u, {20u});
    lit.light_level = 2;
    requireCheck(!isResolvedEmptyPlaceholder(lit, &otbClient, &techReg,
                                             &brushReg, &mockSprites, visCache),
                 "Invisible light emitter must not be hidden");

    auto minimapped = makeBareItem(6495u, 6494u, {20u});
    minimapped.minimap_color = 129;
    requireCheck(!isResolvedEmptyPlaceholder(minimapped, &otbClient, &techReg,
                                             &brushReg, &mockSprites, visCache),
                 "Item with minimap color must not be hidden");

    auto ground = makeBareItem(6496u, 6495u, {20u});
    ground.group = Domain::ItemGroup::Ground;
    requireCheck(!isResolvedEmptyPlaceholder(ground, &otbClient, &techReg,
                                             &brushReg, &mockSprites, visCache),
                 "Ground item must not be hidden");

    auto named = makeBareItem(6498u, 6497u, {20u});
    named.name = "firefly";
    requireCheck(!isResolvedEmptyPlaceholder(named, &otbClient, &techReg,
                                             &brushReg, &mockSprites, visCache),
                 "Named invisible item must not be hidden");
  }

  // Non-Raw XML brush ownership => NOT placeholder
  {
    auto gb = std::make_unique<Brushes::GroundBrush>("invisible ground", 15701u,
                                                     brushReg);
    gb->addGroundItem(15701u, 100);
    brushReg.registerItemBinding(15701u, gb.get());
    brushReg.addBrush(std::move(gb));
    const auto brushOwned = makeBareItem(15701u, 14301u, {20u});
    requireCheck(!isResolvedEmptyPlaceholder(brushOwned, &otbClient, &techReg,
                                             &brushReg, &mockSprites, visCache),
                 "Item owned by non-Raw brush must not be hidden");
  }

  // Sprite visibility cache deduplicates identical sprite IDs
  const size_t beforeQueries = mockSprites.queryCount;
  const auto dupBlank = makeBareItem(15658u, 14265u, {20u});
  requireCheck(isResolvedEmptyPlaceholder(dupBlank, &otbClient, &techReg,
                                          &brushReg, &mockSprites, visCache),
               "Cached blank sprite should remain placeholder");
  requireCheck(mockSprites.queryCount == beforeQueries,
               "Sprite visibility cache failed to deduplicate repeated sprite ID");

  std::cout << "[PASS] All items hard filter & placeholder classification\n";
}

inline void testAllItemsPaletteViewDefaultOnToggleAndCaching() {
  UI::AllItemsPaletteView view;
  UI::HardcodedPaletteContext defaultCtx;
  requireCheck(UI::AllItemsPaletteViewTestAccess::isHideEmptyItems(view, defaultCtx),
               "AllItemsPaletteView Hide empty items toggle must be ON by default");

  Services::ClientDataService clientData;
  Services::TechnicalItemRegistry techReg;
  Brushes::BrushRegistry brushReg;
  Services::AppSettings settings;
  MockSpriteSource mockSprites;
  mockSprites.visibleSprites.insert(10u);

  std::vector<Domain::ItemType> items;
  // Excluded by hard filter:
  items.push_back(makeBareItem(50u, 50u, {10u}));    // < 100
  items.push_back(makeBareItem(80u, 0u, {}));        // MetaItem 80
  items.push_back(makeBareItem(200u, 0u, {10u}));    // client_id == 0
  {
    auto dep = makeBareItem(201u, 201u, {10u});
    dep.group = Domain::ItemGroup::Deprecated;
    items.push_back(std::move(dep));
    auto chg = makeBareItem(202u, 202u, {10u});
    chg.group = Domain::ItemGroup::Charges;
    items.push_back(std::move(chg));
  }
  // Eligible items:
  items.push_back(makeBareItem(460u, 470u, {0u}));       // technical invisible walkable
  items.push_back(makeBareItem(1000u, 1000u, {10u}));    // visible sprite (queued for sprite check)
  items.push_back(makeBareItem(15653u, 14260u, {0u}));   // empty placeholder (sprite 0, immediate)
  {
    auto empty2 = makeBareItem(15654u, 14261u, {});
    empty2.flags = Domain::ItemFlag::None;
    items.push_back(std::move(empty2));                  // empty placeholder (empty sprite_ids, immediate)
  }
  items.push_back(makeBareItem(15655u, 14262u, {20u}));  // blank non-zero sprite (queued for sprite check)
  clientData.getMutableItemDefinitionStore().setItems(std::move(items));

  // Simulate Blank.xml registering RawBrush for 15653 and 15655
  std::unordered_set<const Brushes::IBrush *> assignedWithBlank;
  assignedWithBlank.insert(brushReg.getOrCreateRAWBrush(15653u));
  assignedWithBlank.insert(brushReg.getOrCreateRAWBrush(15655u));

  UI::HardcodedPaletteContext ctx;
  ctx.clientData = &clientData;
  ctx.technicalItems = &techReg;
  ctx.brushRegistry = &brushReg;
  ctx.appSettings = &settings;
  ctx.assignedTilesetBrushes = &assignedWithBlank;
  ctx.assignedTilesetBrushesVersion = 1;

  UI::AllItemsPaletteViewTestAccess::rebuildSource(view, ctx);
  UI::AllItemsPaletteViewTestAccess::rebuildFiltered(view, settings);
  const uint64_t rebuildsAfterInit =
      UI::AllItemsPaletteViewTestAccess::sourceRebuildCount(view);
  requireCheck(rebuildsAfterInit == 1u, "Expected exactly 1 initial source rebuild");

  // Hard-excluded items must NEVER enter allItems_; ItemGroup::Charges (202) IS valid.
  const auto allIds = UI::AllItemsPaletteViewTestAccess::allServerIds(view);
  requireCheck(allIds == std::vector<uint16_t>({202u, 460u, 1000u, 15653u, 15654u, 15655u}),
               "Hard filter mismatch in AllItemsPaletteView::allItems_");
  // Before sprite drain: 15653 and 15654 are immediately empty; 1000 and 15655 are pending sprite check
  requireCheck(UI::AllItemsPaletteViewTestAccess::emptyCount(view) == 2u &&
                   UI::AllItemsPaletteViewTestAccess::pendingSpriteCheckCount(view) == 2u,
               "Expected 2 immediate empties and 2 pending sprite checks");

  // Time-sliced sprite drain: budgetMs=0.0 yields after 1 item (cursor advances, cache retained),
  // then second slice finishes queue, frees spriteVisibleCache_, marks 15655 empty, and keeps 1000.
  UI::AllItemsPaletteViewTestAccess::drainPendingSpriteChecks(view, &mockSprites, 0.0);
  requireCheck(UI::AllItemsPaletteViewTestAccess::pendingSpriteCheckCount(view) == 1u &&
                   UI::AllItemsPaletteViewTestAccess::spriteVisibleCacheSize(view) == 1u,
               "Zero-budget slice must yield after first item while keeping sprite cache alive");
  UI::AllItemsPaletteViewTestAccess::drainPendingSpriteChecks(view, &mockSprites, 1000.0);
  UI::AllItemsPaletteViewTestAccess::rebuildFiltered(view, settings);
  requireCheck(UI::AllItemsPaletteViewTestAccess::pendingSpriteCheckCount(view) == 0u &&
                   UI::AllItemsPaletteViewTestAccess::spriteVisibleCacheSize(view) == 0u &&
                   UI::AllItemsPaletteViewTestAccess::emptyCount(view) == 3u,
               "Completing sprite drain must classify 15655 (transparent sprite 20) as empty and free cache");
  requireCheck(UI::AllItemsPaletteViewTestAccess::filteredServerIds(view) ==
                   std::vector<uint16_t>({202u, 460u, 1000u}),
               "Default ON toggle must hide 15653/15654/15655 (even when in Blank.xml) and keep 202/460/1000");

  // Hover-creating a RawBrush (bumps mutationEpoch, NOT namedBrushEpoch) must NOT trigger source rebuild!
  (void)brushReg.getOrCreateRAWBrush(15654u);
  UI::AllItemsPaletteViewTestAccess::rebuildSource(view, ctx);
  requireCheck(UI::AllItemsPaletteViewTestAccess::sourceRebuildCount(view) == rebuildsAfterInit,
               "getOrCreateRAWBrush must not invalidate AllItemsPaletteView source cache");

  // Toggle OFF reveals placeholders (still never showing < 100 / deprecated / cid=0)
  settings.paletteAllItemsHideEmpty = false;
  UI::AllItemsPaletteViewTestAccess::rebuildFiltered(view, settings);
  requireCheck(UI::AllItemsPaletteViewTestAccess::filteredServerIds(view) ==
                   std::vector<uint16_t>({202u, 460u, 1000u, 15653u, 15654u, 15655u}),
               "Toggling Hide empty OFF must reveal empty placeholders only");

  // Toggle ON hides them again
  settings.paletteAllItemsHideEmpty = true;
  UI::AllItemsPaletteViewTestAccess::rebuildFiltered(view, settings);
  requireCheck(UI::AllItemsPaletteViewTestAccess::filteredServerIds(view) ==
                   std::vector<uint16_t>({202u, 460u, 1000u}),
               "Toggling Hide empty back ON must hide placeholders again");

  // Adding a non-Raw XML brush bumps namedBrushEpoch -> triggers rebuild and exposes bound item 15654
  {
    auto gb = std::make_unique<Brushes::GroundBrush>("bound invis", 15654u, brushReg);
    gb->addGroundItem(15654u, 100);
    brushReg.registerItemBinding(15654u, gb.get());
    brushReg.addBrush(std::move(gb));
  }
  UI::AllItemsPaletteViewTestAccess::rebuildSource(view, ctx);
  UI::AllItemsPaletteViewTestAccess::drainPendingSpriteChecks(view, &mockSprites, 1000.0);
  UI::AllItemsPaletteViewTestAccess::rebuildFiltered(view, settings);
  requireCheck(UI::AllItemsPaletteViewTestAccess::sourceRebuildCount(view) == rebuildsAfterInit + 1u &&
                   UI::AllItemsPaletteViewTestAccess::filteredServerIds(view) ==
                       std::vector<uint16_t>({202u, 460u, 1000u, 15654u}),
               "addBrush() must invalidate cache via namedBrushEpoch and reveal bound item 15654");

  // TechnicalItemRegistry mutation bumps version and triggers source re-evaluation
  const uint64_t verBefore = techReg.getVersion();
  const uint64_t rebuildsBeforeTech =
      UI::AllItemsPaletteViewTestAccess::sourceRebuildCount(view);
  techReg.setCategoryIds(Core::TileIndicatorType::TechInvisibleWalkable,
                         {460u, 15653u}, {470u});
  requireCheck(techReg.getVersion() > verBefore,
               "TechnicalItemRegistry::setCategoryIds must increment version");
  UI::AllItemsPaletteViewTestAccess::rebuildSource(view, ctx);
  UI::AllItemsPaletteViewTestAccess::drainPendingSpriteChecks(view, &mockSprites, 1000.0);
  UI::AllItemsPaletteViewTestAccess::rebuildFiltered(view, settings);
  requireCheck(UI::AllItemsPaletteViewTestAccess::sourceRebuildCount(view) == rebuildsBeforeTech + 1u &&
                   UI::AllItemsPaletteViewTestAccess::emptyCount(view) == 1u &&
                   UI::AllItemsPaletteViewTestAccess::filteredServerIds(view) ==
                       std::vector<uint16_t>({202u, 460u, 1000u, 15653u, 15654u}),
               "Newly classified technical item 15653 must become visible when Hide empty is ON");

  // jumpToBrush on an empty placeholder (15655) must use transientShowEmptyOverride_
  // without mutating persisted appSettings->paletteAllItemsHideEmpty or firing
  // onSettingsChanged(), and must reveal 15655 + queue pendingScrollServerId_.
  {
    int settingsChangedCalls = 0;
    ctx.onSettingsChanged = [&]() { ++settingsChangedCalls; };
    const auto *emptyRaw = brushReg.getOrCreateRAWBrush(15655u);
    requireCheck(view.jumpToBrush(ctx, emptyRaw),
                 "jumpToBrush on empty placeholder 15655 must succeed");
    requireCheck(settings.paletteAllItemsHideEmpty && settingsChangedCalls == 0,
                 "jumpToBrush must not mutate persisted paletteAllItemsHideEmpty or save settings");
    requireCheck(UI::AllItemsPaletteViewTestAccess::hasTransientShowEmptyOverride(view) &&
                     !UI::AllItemsPaletteViewTestAccess::isHideEmptyItems(view, settings) &&
                     UI::AllItemsPaletteViewTestAccess::pendingScrollServerId(view) == 15655u &&
                     UI::AllItemsPaletteViewTestAccess::filteredServerIds(view) ==
                         std::vector<uint16_t>({202u, 460u, 1000u, 15653u, 15654u, 15655u}),
                 "jumpToBrush must activate transient empty override, reveal 15655, and queue scroll");
    ctx.onSettingsChanged = nullptr;
  }

  // onSessionUnbound clears cached data, pending scroll, and transient override
  // while preserving persisted AppSettings toggle state.
  settings.paletteAllItemsHideEmpty = false;
  view.onSessionUnbound();
  requireCheck(UI::AllItemsPaletteViewTestAccess::allCount(view) == 0u &&
                   UI::AllItemsPaletteViewTestAccess::emptyCount(view) == 0u &&
                   UI::AllItemsPaletteViewTestAccess::pendingSpriteCheckCount(view) == 0u &&
                   !UI::AllItemsPaletteViewTestAccess::hasTransientShowEmptyOverride(view) &&
                   !UI::AllItemsPaletteViewTestAccess::pendingScrollServerId(view).has_value() &&
                   !UI::AllItemsPaletteViewTestAccess::isHideEmptyItems(view, settings) &&
                   !settings.paletteAllItemsHideEmpty,
               "onSessionUnbound must clear cached items/counts/queue/pending scroll/override while keeping toggle choice");

  // ByName sort must order by unprefixed item name (NOT "100 - grass"), with
  // unnamed items ordered after named items by serverId tie-breaker, and List
  // view names must not duplicate the server ID.
  {
    Services::ClientDataService sortClient;
    std::vector<Domain::ItemType> sortItems;
    auto makeNamed = [](uint32_t sid, std::string name) {
      auto it = makeBareItem(sid, sid, {10u});
      it.group = Domain::ItemGroup::Ground;
      it.name = std::move(name);
      return it;
    };
    sortItems.push_back(makeNamed(100u, "grass"));
    sortItems.push_back(makeNamed(2000u, "apple"));
    sortItems.push_back(makeNamed(450u, "sand"));
    sortItems.push_back(makeNamed(300u, ""));
    sortItems.push_back(makeNamed(150u, ""));
    sortClient.getMutableItemDefinitionStore().setItems(std::move(sortItems));

    UI::AllItemsPaletteView sortView;
    Services::AppSettings sortSettings;
    sortSettings.paletteSortKey = Services::PaletteSortKey::ByName;
    sortSettings.paletteSortDir = Services::PaletteSortDirection::Ascending;
    UI::HardcodedPaletteContext sortCtx;
    sortCtx.clientData = &sortClient;
    sortCtx.appSettings = &sortSettings;

    UI::AllItemsPaletteViewTestAccess::rebuildSource(sortView, sortCtx);
    UI::AllItemsPaletteViewTestAccess::rebuildFiltered(sortView, sortSettings);
    requireCheck(UI::AllItemsPaletteViewTestAccess::filteredServerIds(sortView) ==
                     std::vector<uint16_t>({2000u, 100u, 450u, 150u, 300u}),
                 "ByName ascending must sort by unprefixed name (apple, grass, sand) then unnamed by serverId");
    requireCheck(UI::AllItemsPaletteViewTestAccess::listDisplayNameFor(sortView, 100u) == "grass" &&
                     UI::AllItemsPaletteViewTestAccess::listDisplayNameFor(sortView, 150u) == "(unnamed)",
                 "List view display names must be unprefixed without duplicate server ID");

    sortSettings.paletteSortDir = Services::PaletteSortDirection::Descending;
    UI::AllItemsPaletteViewTestAccess::rebuildFiltered(sortView, sortSettings);
    requireCheck(UI::AllItemsPaletteViewTestAccess::filteredServerIds(sortView) ==
                     std::vector<uint16_t>({450u, 100u, 2000u, 300u, 150u}),
                 "ByName descending must sort by unprefixed name descending then unnamed descending");
  }

  // Real headless ImGui AllItemsPaletteView::renderBody() hover test:
  // hovering an item row must show the tooltip card with zero BrushRegistry mutation,
  // consume pendingScrollServerId_ inside BeginChild(...), and clear when mouse leaves.
  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(640.0f, 480.0f));
    UI::AllItemsPaletteView hoverView;
    Services::AppSettings hoverSettings;
    hoverSettings.paletteViewMode = Services::PaletteViewMode::List;
    hoverSettings.paletteTooltipEnabled = true;
    hoverSettings.paletteTooltipDelayMs = 0;
    hoverSettings.paletteAllItemsHideEmpty = false;

    Brushes::BrushController bc;
    bc.setBrushRegistry(&brushReg);
    AppLogic::CanvasModeCoordinator mode(bc);

    UI::HardcodedPaletteContext hoverCtx;
    hoverCtx.clientData = &clientData;
    hoverCtx.technicalItems = &techReg;
    hoverCtx.brushRegistry = &brushReg;
    hoverCtx.brushController = &bc;
    hoverCtx.modeCoordinator = &mode;
    hoverCtx.appSettings = &hoverSettings;

    const auto *jumpRaw = brushReg.getOrCreateRAWBrush(1000u);
    requireCheck(hoverView.jumpToBrush(hoverCtx, jumpRaw) &&
                     UI::AllItemsPaletteViewTestAccess::pendingScrollServerId(hoverView) == 1000u,
                 "jumpToBrush must queue pendingScrollServerId_ before renderBody()");

    const uint64_t epochBefore = brushReg.getMutationEpoch();
    auto renderHoverFrame = [&](ImVec2 mousePos) {
      ImGuiIO &io = ImGui::GetIO();
      io.MousePos = mousePos;
      TestHarness::runImGuiFrame([&] {
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(320.0f, 240.0f), ImGuiCond_Always);
        if (ImGui::Begin("AllItemsHoverTest", nullptr,
                         ImGuiWindowFlags_NoDecoration)) {
          hoverView.renderBody(hoverCtx, false);
        }
        ImGui::End();
      });
    };

    // Frame 1 lays out the window & child region and consumes pendingScrollServerId_.
    renderHoverFrame(ImVec2(80.0f, 24.0f));
    requireCheck(!UI::AllItemsPaletteViewTestAccess::pendingScrollServerId(hoverView).has_value(),
                 "AllItemsPaletteView::renderBody() must consume pendingScrollServerId_ inside BeginChild");
    // Frame 2 hovers the first rendered List row with real ImGui hit-testing.
    renderHoverFrame(ImVec2(80.0f, 24.0f));
    requireCheck(UI::AllItemsPaletteViewTestAccess::isTooltipShown(hoverView) &&
                     brushReg.getMutationEpoch() == epochBefore,
                 "Real AllItemsPaletteView::renderBody() hover must show tooltip without mutating BrushRegistry");
    // Frame 3 moves mouse outside window -> tooltip dismisses cleanly.
    renderHoverFrame(ImVec2(500.0f, 400.0f));
    requireCheck(!UI::AllItemsPaletteViewTestAccess::isTooltipShown(hoverView) &&
                     brushReg.getMutationEpoch() == epochBefore,
                 "Moving mouse away from AllItemsPaletteView must dismiss tooltip with zero BrushRegistry mutation");

    // PaletteWindowManager::jumpToBrush falls back to hardcoded:all_items for uncataloged RAW brushes.
    Domain::Tileset::TilesetRegistry tsReg;
    Domain::Palette::PaletteRegistry palReg;
    UI::PaletteWindowManager pwm;
    pwm.setModeCoordinator(&mode);
    pwm.initialize(&clientData, nullptr, &bc, tsReg, palReg, &settings, &brushReg);
    auto *rawBrush = brushReg.getOrCreateRAWBrush(1000u);
    requireCheck(rawBrush != nullptr, "Expected RAW brush 1000");
    pwm.jumpToBrush("", "", rawBrush);
    requireCheck(pwm.isPaletteWindowVisible("hardcoded:all_items"),
                 "executeJumpToBrush on uncataloged RAW brush must fall back to hardcoded:all_items");
  }

  std::cout << "[PASS] AllItemsPaletteView default-ON toggle, drain & caching\n";
}

} // namespace AllItemsTestUtil
