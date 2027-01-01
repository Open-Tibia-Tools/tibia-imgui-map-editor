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
#include "Services/ConfigService.h"
#include "Services/ConfigTomlAccess.h"
#include "Services/TechnicalItemRegistry.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Helpers/AllItemsCatalogCache.h"
#include "UI/Helpers/AllItemsModel.h"
#include "UI/Windows/Palettes/AllItemsPaletteView.h"
#include "UI/Widgets/PaletteTooltipCard.h"
#include "UI/Windows/PaletteWindowManager.h"

#include <cstdint>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <toml++/toml.hpp>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace AllItemsTestUtil {

using namespace MapEditor;

[[nodiscard]] inline std::vector<uint16_t>
collectCacheServerIds(const UI::AllItemsCatalogCache &cache) {
  std::vector<uint16_t> ids;
  const auto entries = cache.entries();
  ids.reserve(entries.size());
  for (const auto &entry : entries) {
    ids.push_back(entry.serverId);
  }
  return ids;
}

[[nodiscard]] inline std::vector<uint16_t>
collectVisibleIds(const UI::AllItemsCatalogCache &cache, bool hideEmpty) {
  const auto ids = cache.visibleItemIds(hideEmpty);
  return std::vector<uint16_t>(ids.begin(), ids.end());
}

[[nodiscard]] inline bool isTooltipActiveThisFrame() noexcept {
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
}

[[nodiscard]] inline ImGuiWindow *
findWindowContaining(std::string_view needle) noexcept {
  ImGuiContext *g = ImGui::GetCurrentContext();
  if (!g) {
    return nullptr;
  }
  for (ImGuiWindow *w : g->Windows) {
    if (w && w->Name &&
        std::string_view(w->Name).find(needle) != std::string_view::npos) {
      return w;
    }
  }
  return nullptr;
}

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
  requireCheck(view.effectiveHideEmpty(defaultCtx),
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

  UI::AllItemsCatalogCache cache;
  const UI::AllItemsCatalogCache::SourceContext cacheCtx{
      .clientData = &clientData,
      .technicalItems = &techReg,
      .brushRegistry = &brushReg,
      .populateDisplayMetadata = true,
  };
  requireCheck(cache.syncSourceIfNeeded(cacheCtx),
               "Expected initial AllItemsCatalogCache source rebuild");
  requireCheck(!cache.syncSourceIfNeeded(cacheCtx),
               "Unchanged syncSourceIfNeeded must be a no-op cache hit");

  // Hard-excluded items must NEVER enter allItems_; ItemGroup::Charges (202) IS valid.
  requireCheck(collectCacheServerIds(cache) ==
                   std::vector<uint16_t>({202u, 460u, 1000u, 15653u, 15654u, 15655u}),
               "Hard filter mismatch in AllItemsCatalogCache");
  // Before sprite drain: 15653 and 15654 are immediately empty; 1000 and 15655 are pending sprite check
  requireCheck(cache.hiddenEmptyCount() == 2u && cache.hasPendingSpriteChecks(),
               "Expected 2 immediate empties and pending sprite checks");

  // Time-sliced sprite drain: budgetMs=0.0 yields after 1 item, then second slice
  // finishes queue, marks 15655 (transparent sprite 20) empty, and keeps 1000.
  const size_t queriesBeforeDrain = mockSprites.queryCount;
  (void)cache.drainPendingSpriteChecks(&mockSprites, 0.0);
  requireCheck(cache.hasPendingSpriteChecks() &&
                   mockSprites.queryCount == queriesBeforeDrain + 1u,
               "Zero-budget slice must process 1 item and yield with remaining checks");
  requireCheck(cache.drainPendingSpriteChecks(&mockSprites, 1000.0) &&
                   !cache.hasPendingSpriteChecks() &&
                   cache.hiddenEmptyCount() == 3u,
               "Completing sprite drain must classify 15655 (transparent sprite 20) as empty");
  requireCheck(collectVisibleIds(cache, true) ==
                   std::vector<uint16_t>({202u, 460u, 1000u}),
               "Default ON toggle must hide 15653/15654/15655 (even when in Blank.xml) and keep 202/460/1000");

  view.rebuildSourceIfNeeded(ctx);
  view.drainPendingSpriteChecks(&mockSprites, 1000.0);
  view.rebuildFiltered(settings);
  const auto viewIndices = [&]() {
    const auto span = view.filteredIndices();
    return std::vector<size_t>(span.begin(), span.end());
  };
  requireCheck(viewIndices() == std::vector<size_t>({0u, 1u, 2u}),
               "AllItemsPaletteView default ON filter must keep indices for 202/460/1000");

  // Hover-creating a RawBrush (bumps mutationEpoch, NOT namedBrushEpoch) must NOT trigger source rebuild!
  (void)brushReg.getOrCreateRAWBrush(15654u);
  requireCheck(!cache.syncSourceIfNeeded(cacheCtx),
               "getOrCreateRAWBrush must not invalidate AllItemsCatalogCache source");

  // Toggle OFF reveals placeholders (still never showing < 100 / deprecated / cid=0)
  settings.paletteAllItemsHideEmpty = false;
  view.rebuildFiltered(settings);
  requireCheck(viewIndices() == std::vector<size_t>({0u, 1u, 2u, 3u, 4u, 5u}) &&
                   collectVisibleIds(cache, false) ==
                       std::vector<uint16_t>({202u, 460u, 1000u, 15653u, 15654u, 15655u}),
               "Toggling Hide empty OFF must reveal empty placeholders only");

  // Toggle ON hides them again
  settings.paletteAllItemsHideEmpty = true;
  view.rebuildFiltered(settings);
  requireCheck(viewIndices() == std::vector<size_t>({0u, 1u, 2u}),
               "Toggling Hide empty back ON must hide placeholders again");

  // Adding a non-Raw XML brush bumps namedBrushEpoch -> triggers rebuild and exposes bound item 15654
  {
    auto gb = std::make_unique<Brushes::GroundBrush>("bound invis", 15654u, brushReg);
    gb->addGroundItem(15654u, 100);
    brushReg.registerItemBinding(15654u, gb.get());
    brushReg.addBrush(std::move(gb));
  }
  requireCheck(cache.syncSourceIfNeeded(cacheCtx),
               "addBrush() must invalidate cache via namedBrushEpoch");
  (void)cache.drainPendingSpriteChecks(&mockSprites, 1000.0);
  view.rebuildSourceIfNeeded(ctx);
  view.drainPendingSpriteChecks(&mockSprites, 1000.0);
  view.rebuildFiltered(settings);
  requireCheck(collectVisibleIds(cache, true) ==
                   std::vector<uint16_t>({202u, 460u, 1000u, 15654u}) &&
                   viewIndices() == std::vector<size_t>({0u, 1u, 2u, 4u}),
               "addBrush() must expose bound item 15654");

  // TechnicalItemRegistry mutation bumps version and triggers source re-evaluation
  const uint64_t verBefore = techReg.getVersion();
  {
    Services::ConfigService techCfg;
    setConfigArray(techCfg, "technical_items.invisible_walkable.server_ids",
                   toml::array{460, 15653});
    setConfigArray(techCfg, "technical_items.invisible_walkable.client_ids",
                   toml::array{470});
    techReg.loadFromConfig(techCfg);
  }
  requireCheck(techReg.getVersion() > verBefore,
               "TechnicalItemRegistry::loadFromConfig must increment version");
  requireCheck(cache.syncSourceIfNeeded(cacheCtx),
               "TechnicalItemRegistry version bump must invalidate source cache");
  (void)cache.drainPendingSpriteChecks(&mockSprites, 1000.0);
  view.rebuildSourceIfNeeded(ctx);
  view.drainPendingSpriteChecks(&mockSprites, 1000.0);
  view.rebuildFiltered(settings);
  requireCheck(cache.hiddenEmptyCount() == 1u &&
                   collectVisibleIds(cache, true) ==
                       std::vector<uint16_t>({202u, 460u, 1000u, 15653u, 15654u}) &&
                   viewIndices() == std::vector<size_t>({0u, 1u, 2u, 3u, 4u}),
               "Newly classified technical item 15653 must become visible when Hide empty is ON");

  // jumpToBrush on an empty placeholder (15655) must activate transient empty override
  // without mutating persisted appSettings->paletteAllItemsHideEmpty or firing
  // onSettingsChanged(), and must reveal 15655.
  {
    int settingsChangedCalls = 0;
    ctx.onSettingsChanged = [&]() { ++settingsChangedCalls; };
    const auto *emptyRaw = brushReg.getOrCreateRAWBrush(15655u);
    requireCheck(view.jumpToBrush(ctx, emptyRaw),
                 "jumpToBrush on empty placeholder 15655 must succeed");
    requireCheck(settings.paletteAllItemsHideEmpty && settingsChangedCalls == 0,
                 "jumpToBrush must not mutate persisted paletteAllItemsHideEmpty or save settings");
    requireCheck(!view.effectiveHideEmpty(settings) &&
                     viewIndices() == std::vector<size_t>({0u, 1u, 2u, 3u, 4u, 5u}),
                 "jumpToBrush must activate transient empty override and reveal 15655");
    ctx.onSettingsChanged = nullptr;
  }

  // onSessionUnbound clears cached data and transient override while preserving
  // persisted AppSettings toggle state.
  view.onSessionUnbound();
  requireCheck(view.filteredIndices().empty() &&
                   view.effectiveHideEmpty(settings) &&
                   settings.paletteAllItemsHideEmpty,
               "onSessionUnbound must clear filtered items and transient empty override");
  settings.paletteAllItemsHideEmpty = false;
  view.onSessionUnbound();
  requireCheck(!view.effectiveHideEmpty(settings) &&
                   !settings.paletteAllItemsHideEmpty,
               "onSessionUnbound must preserve persisted toggle choice");
  cache.clear();
  requireCheck(cache.entries().empty() && cache.hiddenEmptyCount() == 0u &&
                   !cache.hasPendingSpriteChecks(),
               "AllItemsCatalogCache::clear() must reset cached items, counts, and pending queue");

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
    // Sorted by serverId: [0]=100(grass), [1]=150(""), [2]=300(""), [3]=450(sand), [4]=2000(apple)
    sortItems.push_back(makeNamed(100u, "grass"));
    sortItems.push_back(makeNamed(2000u, "apple"));
    sortItems.push_back(makeNamed(450u, "sand"));
    sortItems.push_back(makeNamed(300u, ""));
    sortItems.push_back(makeNamed(150u, ""));
    sortClient.getMutableItemDefinitionStore().setItems(std::move(sortItems));

    UI::AllItemsCatalogCache sortCache;
    requireCheck(sortCache.syncSourceIfNeeded({.clientData = &sortClient,
                                               .populateDisplayMetadata = true}),
                 "sortCache initial sync failed");
    const auto *e100 = sortCache.findByServerId(100u);
    const auto *e150 = sortCache.findByServerId(150u);
    requireCheck(e100 != nullptr && e100->listDisplayName == "grass" &&
                     e150 != nullptr && e150->listDisplayName == "(unnamed)",
                 "List view display names must be unprefixed without duplicate server ID");

    UI::AllItemsPaletteView sortView;
    Services::AppSettings sortSettings;
    sortSettings.paletteSortKey = Services::PaletteSortKey::ByName;
    sortSettings.paletteSortDir = Services::PaletteSortDirection::Ascending;
    UI::HardcodedPaletteContext sortCtx;
    sortCtx.clientData = &sortClient;
    sortCtx.appSettings = &sortSettings;

    auto collectSortedIds = [&]() {
      std::vector<uint16_t> out;
      const auto entries = sortCache.entries();
      for (const size_t idx : sortView.filteredIndices()) {
        out.push_back(entries[idx].serverId);
      }
      return out;
    };

    sortView.rebuildSourceIfNeeded(sortCtx);
    sortView.rebuildFiltered(sortSettings);
    requireCheck(collectSortedIds() ==
                     std::vector<uint16_t>({2000u, 100u, 450u, 150u, 300u}),
                 "ByName ascending must sort by unprefixed name (apple, grass, sand) then unnamed by serverId");

    sortSettings.paletteSortDir = Services::PaletteSortDirection::Descending;
    sortView.rebuildFiltered(sortSettings);
    requireCheck(collectSortedIds() ==
                     std::vector<uint16_t>({450u, 100u, 2000u, 300u, 150u}),
                 "ByName descending must sort by unprefixed name descending then unnamed descending");

    // Bumping catalogEpoch with the same ClientDataService* and same item count
    // must invalidate and rebuild AllItemsCatalogCache.
    requireCheck(!sortCache.syncSourceIfNeeded({.clientData = &sortClient,
                                                .populateDisplayMetadata = true}),
                 "sortCache must hit when catalogEpoch is unchanged");
    std::vector<Domain::ItemType> renamedItems;
    renamedItems.push_back(makeNamed(100u, "lush grass"));
    renamedItems.push_back(makeNamed(2000u, "apple"));
    renamedItems.push_back(makeNamed(450u, "sand"));
    renamedItems.push_back(makeNamed(300u, ""));
    renamedItems.push_back(makeNamed(150u, ""));
    sortClient.setItems(std::move(renamedItems));
    requireCheck(sortCache.syncSourceIfNeeded({.clientData = &sortClient,
                                               .populateDisplayMetadata = true}),
                 "sortCache must rebuild when catalogEpoch changes with same item count");
    const auto *renamed100 = sortCache.findByServerId(100u);
    requireCheck(renamed100 != nullptr && renamed100->listDisplayName == "lush grass",
                 "sortCache must reflect updated item name after catalogEpoch bump");
  }

  // Real headless ImGui AllItemsPaletteView::renderBody() hover & scroll test:
  // hovering an item row must show the tooltip card with zero BrushRegistry mutation,
  // consume pending scroll inside BeginChild(...), and clear when mouse leaves.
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

    clientData.sealCatalog();
    requireCheck(clientData.getItemDefinitionStore().isCatalogSealed(),
                 "clientData must be sealed before AllItemsPaletteView::renderBody() hover test");
    UI::HardcodedPaletteContext hoverCtx;
    hoverCtx.clientData = &clientData;
    hoverCtx.technicalItems = &techReg;
    hoverCtx.brushRegistry = &brushReg;
    hoverCtx.brushController = &bc;
    hoverCtx.modeCoordinator = &mode;
    hoverCtx.appSettings = &hoverSettings;

    const auto *jumpRaw = brushReg.getOrCreateRAWBrush(1000u);
    requireCheck(hoverView.jumpToBrush(hoverCtx, jumpRaw),
                 "jumpToBrush must succeed before renderBody()");

    const uint64_t epochBefore = brushReg.getMutationEpoch();
    auto renderHoverFrame = [&](ImVec2 mousePos) {
      ImGuiIO &io = ImGui::GetIO();
      io.MousePos = mousePos;
      TestHarness::runImGuiFrame([&] {
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(320.0f, 140.0f), ImGuiCond_Always);
        if (ImGui::Begin("AllItemsHoverTest", nullptr,
                         ImGuiWindowFlags_NoDecoration)) {
          hoverView.renderBody(hoverCtx, false);
        }
        ImGui::End();
      });
    };

    // Frame 1 lays out the window & child region and applies pending scroll for item 1000.
    renderHoverFrame(ImVec2(80.0f, 24.0f));
    // Frame 2 lands on scrolled row (item 1000) and hovers it with real ImGui hit-testing.
    renderHoverFrame(ImVec2(80.0f, 24.0f));
    ImGuiWindow *gridWin = findWindowContaining("##AllItemsGrid");
    requireCheck(gridWin != nullptr && gridWin->Scroll.y > 0.0f,
                 "AllItemsPaletteView::renderBody() must apply pending scroll inside BeginChild");
    requireCheck(isTooltipActiveThisFrame() &&
                     brushReg.getMutationEpoch() == epochBefore,
                 "Real AllItemsPaletteView::renderBody() hover must show tooltip without mutating BrushRegistry");
    // Frame 3 resets scroll and moves mouse outside window -> scroll stays consumed & tooltip dismisses.
    gridWin->Scroll.y = 0.0f;
    renderHoverFrame(ImVec2(500.0f, 400.0f));
    requireCheck(gridWin->Scroll.y == 0.0f &&
                     !isTooltipActiveThisFrame() &&
                     brushReg.getMutationEpoch() == epochBefore,
                 "Moving mouse away from AllItemsPaletteView must dismiss tooltip and not re-scroll");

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
