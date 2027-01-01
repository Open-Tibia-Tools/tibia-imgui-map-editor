#include "Core/TileIndicatorTypes.h"
#include "Domain/FormatRules.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/Tile.h"
#include "IO/Loader/SourceFragments.h"
#include "Rendering/Tile/ChunkRenderingStrategy.h"
#include "Rendering/Tile/TileIndicatorEmitter.h"
#include "Services/ClientCreatureRegistry.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/ConfigTomlAccess.h"
#include "Services/ItemDefinitionResolver.h"
#include "Services/TechnicalItemRegistry.h"
#include "Services/ViewSettings.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "Tests/TestEntry.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <toml++/toml.hpp>
#include <vector>

namespace {

using namespace MapEditor;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void testIndicatorVisualMetadata() {
  using T = Core::TileIndicatorType;
  const T allTypes[] = {
      T::HouseEntry,           T::Spawn,
      T::TownTemple,           T::Waypoint,
      T::TechInvisibleStair,   T::TechInvisibleWalkable,
      T::TechInvisibleWall,    T::TechPrimalLight,
      T::InvalidGround,        T::InvalidItem,
      T::InvalidZone,          T::NpcSpawn,
      T::ZonePZ,
      T::ZoneNoPvP,            T::ZoneNoLogout,
      T::ZonePvP,              T::House,
      T::GuildHall,            T::OptionalBorder,
      T::Eraser,
  };

  for (T type : allTypes) {
    const auto vis = Core::getTileIndicatorVisual(type);
    require(vis.fullLabel && vis.fullLabel[0] != '\0',
            "TileIndicatorType missing fullLabel");
    require(vis.shortLabel && vis.shortLabel[0] != '\0',
            "TileIndicatorType missing shortLabel");
    require(static_cast<uint8_t>(type) > 0, "Invalid enum ordinal");
  }

  require(Core::isGpuTileIndicator(T::HouseEntry), "HouseEntry must be GPU");
  require(Core::isGpuTileIndicator(T::InvalidZone), "InvalidZone must be GPU");
  require(Core::isGpuTileIndicator(T::NpcSpawn), "NpcSpawn must be GPU");
  const auto npcVis = Core::getTileIndicatorVisual(T::NpcSpawn);
  require(std::string(npcVis.fullLabel) == "npc" && npcVis.r == 255 &&
              npcVis.g == 153 && npcVis.b == 0,
          "NpcSpawn indicator must be orange #FF9900 'npc'");
  require(!Core::isGpuTileIndicator(T::ZonePZ), "ZonePZ must be UI-only");
  require(!Core::isGpuTileIndicator(T::Eraser), "Eraser must be UI-only");

  require(Core::isTechnicalIndicator(T::TechInvisibleStair),
          "Stair must be tech");
  require(Core::isTechnicalIndicator(T::TechPrimalLight),
          "PrimalLight must be tech");
  require(!Core::isTechnicalIndicator(T::HouseEntry),
          "HouseEntry must not be tech");
  std::cout << "[PASS] Indicator visual metadata\n";
}

void testTechnicalItemRegistryDefaults() {
  using T = Core::TileIndicatorType;
  Services::TechnicalItemRegistry reg;

  // OTB mode (hasOtb = true): checks serverIds first, then clientIds fallback
  require(reg.classify(459, 0, true) == T::TechInvisibleStair,
          "OTB SID 459 -> TechInvisibleStair");
  require(reg.classify(460, 0, true) == T::TechInvisibleWalkable,
          "OTB SID 460 -> TechInvisibleWalkable");
  require(reg.classify(1548, 0, true) == T::TechInvisibleWall,
          "OTB SID 1548 -> TechInvisibleWall");
  require(reg.classify(459, 0, true) != T::TechInvisibleWall,
          "459 must not be invisible wall");
  require(reg.classify(9999, 39092, true) == T::TechPrimalLight,
          "OTB CID 39092 -> TechPrimalLight fallback");
  require(reg.classify(100, 100, true) == T::None, "Non-tech OTB item -> None");

  // Protobuf mode (hasOtb = false): matches clientIds
  require(reg.classify(0, 469, false) == T::TechInvisibleStair,
          "Protobuf CID 469 -> TechInvisibleStair");
  for (uint32_t cid : {470u, 17970u, 20028u, 34168u}) {
    require(reg.classify(0, cid, false) == T::TechInvisibleWalkable,
            "Protobuf CID -> TechInvisibleWalkable");
  }
  require(reg.classify(0, 2187, false) == T::TechInvisibleWall,
          "Protobuf CID 2187 -> TechInvisibleWall");
  require(reg.classify(0, 39368, false) == T::TechPrimalLight,
          "Protobuf CID 39368 -> TechPrimalLight");
  require(reg.classify(459, 0, false) == T::TechInvisibleStair ||
              reg.classify(0, 469, false) == T::TechInvisibleStair,
          "Protobuf stair lookup");
  require(reg.classify(0, 12345, false) == T::None,
          "Non-tech Protobuf item -> None");
  std::cout << "[PASS] TechnicalItemRegistry defaults\n";
}

void testTechnicalItemRegistryConfigRoundTrip() {
  using T = Core::TileIndicatorType;
  const auto tempPath =
      std::filesystem::temp_directory_path() / "tme_tech_items_test.toml";
  std::error_code ec;
  std::filesystem::remove(tempPath, ec);

  Services::ConfigService seedCfg;
  setConfigArray(seedCfg, "technical_items.invisible_stairs.server_ids",
                 toml::array{777, 778});
  setConfigArray(seedCfg, "technical_items.invisible_stairs.client_ids",
                 toml::array{888});
  // Explicit empty override must survive round-trip instead of reverting.
  setConfigArray(seedCfg, "technical_items.primal_lights.server_ids", toml::array{});
  setConfigArray(seedCfg, "technical_items.primal_lights.client_ids", toml::array{});

  Services::TechnicalItemRegistry writer;
  writer.loadFromConfig(seedCfg);

  {
    Services::ConfigService cfg;
    cfg.setConfigPath(tempPath);
    writer.saveToConfig(cfg);
    require(cfg.save(), "Failed to save temp config.toml");
  }

  Services::TechnicalItemRegistry reader;
  {
    Services::ConfigService cfg;
    cfg.setConfigPath(tempPath);
    require(cfg.load(), "Failed to reload temp config.toml");
    reader.loadFromConfig(cfg);
  }

  require(reader.classify(777, 0, true) == T::TechInvisibleStair,
          "Reloaded SID 777 -> TechInvisibleStair");
  require(reader.classify(459, 0, true) == T::None,
          "Replaced default SID 459 must be None");
  require(reader.classify(0, 888, false) == T::TechInvisibleStair,
          "Reloaded CID 888 -> TechInvisibleStair");
  require(reader.classify(0, 39092, false) == T::None,
          "Explicit empty primal_lights must remain empty");

  std::filesystem::remove(tempPath, ec);
  std::cout << "[PASS] TechnicalItemRegistry TOML round-trip\n";
}

void testComputeViewKeyInvariance() {
  Services::ViewSettings base{};
  const uint64_t baseKey =
      Rendering::ChunkRenderingStrategy::computeViewKey(base, false);

  Services::ViewSettings toggled = base;
  toggled.show_houses = !base.show_houses;
  toggled.show_blocking = !base.show_blocking;
  toggled.ext_house_shader = !base.ext_house_shader;
  toggled.ext_pathing_shader = !base.ext_pathing_shader;
  toggled.show_technical_items = !base.show_technical_items;
  toggled.show_invalid_tiles = !base.show_invalid_tiles;
  toggled.show_invalid_zones = !base.show_invalid_zones;
  toggled.show_towns = !base.show_towns;
  toggled.show_invalid_items = !base.show_invalid_items;

  require(Rendering::ChunkRenderingStrategy::computeViewKey(toggled, false) ==
              baseKey,
          "Uniform-driven overlay toggles must NOT change view_key when "
          "secondary client is inactive");

  // With secondary client active, show_invalid_items DOES affect sprite IDs.
  const uint64_t secOff =
      Rendering::ChunkRenderingStrategy::computeViewKey(base, true);
  require(Rendering::ChunkRenderingStrategy::computeViewKey(toggled, true) !=
              secOff,
          "show_invalid_items must change view_key when secondary client is "
          "active");

  // P0-07 / P0-15: RenderParityFlags affect view_key.
  Domain::RenderParityFlags canary_flags{};
  canary_flags.fluid_mapping = Domain::FluidMapping::Canary;
  const uint64_t vk_canary = Rendering::ChunkRenderingStrategy::computeViewKey(
      base, false, 0, canary_flags);
  require(vk_canary != baseKey,
          "fluid_mapping change must invalidate computeViewKey");

  Domain::RenderParityFlags dep_flags{};
  dep_flags.disallow_deprecated_items = true;
  require(Rendering::ChunkRenderingStrategy::computeViewKey(
              base, false, 0, dep_flags) != baseKey,
          "disallow_deprecated_items must invalidate computeViewKey");

  // P2-01: zoom-gated effective_animate_items / effective_animate_creatures
  Services::ViewSettings zoomed_out = base;
  zoomed_out.zoom = 0.10f; // < ANIMATION_ZOOM_THRESHOLD (0.20f)
  zoomed_out.animate_items = true;
  zoomed_out.animate_creatures = true;
  const uint64_t vk_zoom_out_on =
      Rendering::ChunkRenderingStrategy::computeViewKey(zoomed_out, false);
  Services::ViewSettings zoomed_out_off = zoomed_out;
  zoomed_out_off.animate_items = false;
  zoomed_out_off.animate_creatures = false;
  require(vk_zoom_out_on ==
              Rendering::ChunkRenderingStrategy::computeViewKey(zoomed_out_off, false),
          "Below ANIMATION_ZOOM_THRESHOLD, animation toggles must collapse to false in view_key");
  require(vk_zoom_out_on != baseKey,
          "Crossing ANIMATION_ZOOM_THRESHOLD must change view_key so cached chunks reset to frame 0");

  // max_tile_visible_things >= 16 must saturate to 15 (never wrap around to 0)
  Domain::RenderParityFlags vis_0{};
  vis_0.max_tile_visible_things = 0u;
  Domain::RenderParityFlags vis_15{};
  vis_15.max_tile_visible_things = 15u;
  Domain::RenderParityFlags vis_16{};
  vis_16.max_tile_visible_things = 16u;
  Domain::RenderParityFlags vis_255{};
  vis_255.max_tile_visible_things = 255u;
  const uint64_t vk_vis_0 =
      Rendering::ChunkRenderingStrategy::computeViewKey(base, false, 0, vis_0);
  const uint64_t vk_vis_15 =
      Rendering::ChunkRenderingStrategy::computeViewKey(base, false, 0, vis_15);
  const uint64_t vk_vis_16 =
      Rendering::ChunkRenderingStrategy::computeViewKey(base, false, 0, vis_16);
  const uint64_t vk_vis_255 =
      Rendering::ChunkRenderingStrategy::computeViewKey(base, false, 0, vis_255);
  require(vk_vis_15 != vk_vis_0,
          "max_tile_visible_things=15 and 0 must produce distinct view keys");
  require(vk_vis_16 == vk_vis_15 && vk_vis_255 == vk_vis_15 &&
              vk_vis_16 != vk_vis_0,
          "max_tile_visible_things >= 16 must saturate to 15 rather than wrapping to 0");

  // ClampEmptySplashToWater quirk must invalidate computeViewKey
  Domain::RenderParityFlags splash_clamp{};
  splash_clamp.stack_quirks = Domain::StackOrderQuirks::ClampEmptySplashToWater;
  require(Rendering::ChunkRenderingStrategy::computeViewKey(
              base, false, 0, splash_clamp) != baseKey,
          "ClampEmptySplashToWater must invalidate computeViewKey");

  std::cout << "[PASS] ChunkRenderingStrategy::computeViewKey invariance & parity hashing\n";
}

void testItemRenderInvalidAndGroundlessBlocking() {
  // P0-15: isItemRenderInvalid
  Domain::ItemType valid_type;
  valid_type.server_id = 100;
  valid_type.client_id = 100;
  valid_type.sprite_ids = {1};

  Domain::ItemType deprecated_type = valid_type;
  deprecated_type.group = Domain::ItemGroup::Deprecated;

  Domain::Item normal_item(100);
  require(!Rendering::isItemRenderInvalid(&normal_item, &valid_type, true),
          "Valid item must not be invalid");
  require(Rendering::isItemRenderInvalid(&normal_item, &deprecated_type, true),
          "Deprecated item must be invalid when disallow_deprecated_items=true");
  require(!Rendering::isItemRenderInvalid(&normal_item, &deprecated_type, false),
          "Deprecated item must be allowed when disallow_deprecated_items=false");
  require(Rendering::isItemRenderInvalid(&normal_item, nullptr, false),
          "Null type must be invalid");

  Domain::ItemType zero_cid = valid_type;
  zero_cid.client_id = 0;
  require(Rendering::isItemRenderInvalid(&normal_item, &zero_cid, false),
          "Zero client_id must be invalid");

  // P1-29: tileHasNonTechBlocking treats groundless tiles with items as blocking
  Domain::Tile empty_tile(Domain::Position{1, 1, 7});
  require(!Rendering::tileHasNonTechBlocking(empty_tile, nullptr, nullptr),
          "Empty groundless tile has no items to mark blocking");

  Domain::ItemType border_type;
  border_type.server_id = 200;
  border_type.client_id = 200;
  border_type.flags = Domain::ItemFlag::AlwaysOnBottom;
  border_type.always_on_top_order = 1;
  border_type.sprite_ids = {2};

  Domain::Tile groundless_border_tile(Domain::Position{2, 1, 7});
  auto b_item = std::make_unique<Domain::Item>(200);
  b_item->setType(&border_type);
  groundless_border_tile.addItem(std::move(b_item));
  require(Rendering::tileHasNonTechBlocking(groundless_border_tile, nullptr, nullptr),
          "P1-29: Groundless tile with non-blocking border must report blocking");

  Domain::ItemType ground_type;
  ground_type.server_id = 101;
  ground_type.client_id = 101;
  ground_type.group = Domain::ItemGroup::Ground;
  ground_type.sprite_ids = {3};
  groundless_border_tile.emplaceGround(101, &ground_type);
  require(!Rendering::tileHasNonTechBlocking(groundless_border_tile, nullptr, nullptr),
          "Walkable ground + non-blocking border must not report blocking");

  std::cout << "[PASS] isItemRenderInvalid (P0-15) & groundless blocking (P1-29)\n";
}

void testBitmapMasks() {
  using T = Core::TileIndicatorType;
  auto hasAnyBit = [](const std::array<uint32_t, 7> &mask) {
    for (uint32_t row : mask) {
      if (row != 0u) return true;
    }
    return false;
  };

  for (T type : {T::HouseEntry, T::Spawn, T::TownTemple, T::Waypoint,
                 T::TechInvisibleStair, T::TechInvisibleWalkable,
                 T::TechInvisibleWall, T::TechPrimalLight, T::InvalidGround,
                 T::InvalidItem, T::InvalidZone, T::NpcSpawn}) {
    require(hasAnyBit(Core::getTileIndicatorBitmapMask(type)),
            "GPU indicator type must have non-zero bitmap mask");
  }

  const std::array<uint32_t, 7> expectedStair{
      0x00081000u, 0x00003800u, 0x00699300u, 0x00AA1080u,
      0x002B1100u, 0x002A9200u, 0x002B2180u};
  const std::array<uint32_t, 7> expectedWalk{
      0x00140000u, 0x00140000u, 0x0054D100u, 0x00351100u,
      0x00359500u, 0x00555500u, 0x00558A00u};
  const std::array<uint32_t, 7> expectedWall{
      0x00200880u, 0x00200880u, 0x00AC4980u, 0x0062AA80u,
      0x0062AA80u, 0x00A2AA80u, 0x00AC4980u};
  require(Core::getTileIndicatorBitmapMask(T::TechInvisibleStair) ==
              expectedStair,
          "Stair mask mismatch");
  require(Core::getTileIndicatorBitmapMask(T::TechInvisibleWalkable) ==
              expectedWalk,
          "Walk mask mismatch");
  require(Core::getTileIndicatorBitmapMask(T::TechInvisibleWall) ==
              expectedWall,
          "Wall mask mismatch");
  require(Core::getTileIndicatorBitmapMask(T::InvalidGround) ==
              Core::getTileIndicatorBitmapMask(T::InvalidItem) &&
              Core::getTileIndicatorBitmapMask(T::InvalidItem) ==
                  Core::getTileIndicatorBitmapMask(T::InvalidZone),
          "Invalid indicator masks must match");

  for (T type : {T::None, T::ZonePZ, T::ZoneNoPvP, T::ZoneNoLogout, T::ZonePvP,
                 T::House, T::GuildHall, T::OptionalBorder, T::Eraser}) {
    require(!hasAnyBit(Core::getTileIndicatorBitmapMask(type)),
            "Non-GPU indicator type must have all-zero bitmap mask");
  }
  std::cout << "[PASS] Tile indicator bitmap masks\n";
}

void testClientDataIdSpaceAndTechnicalClassification() {
  using DS = Domain::ItemDataSource;
  using T = Core::TileIndicatorType;

  // 1) ItemDefinitionResolver::idSpaceForSource single source of truth
  const auto otbSpace = Services::ItemDefinitionResolver::idSpaceForSource(DS::OTB);
  const auto srvSpace = Services::ItemDefinitionResolver::idSpaceForSource(DS::SRV);
  const auto datSpace = Services::ItemDefinitionResolver::idSpaceForSource(DS::DAT);
  const auto pbSpace = Services::ItemDefinitionResolver::idSpaceForSource(DS::Protobuf);
  require(otbSpace.uses_server_id_space && !otbSpace.client_id_is_authoritative,
          "OTB must use server-ID space without client-ID authority");
  require(!srvSpace.uses_server_id_space && !srvSpace.client_id_is_authoritative,
          "SRV must not use OTB server-ID space and must not fall back to client ID");
  require(!datSpace.uses_server_id_space && datSpace.client_id_is_authoritative,
          "DAT must be client-ID authoritative without OTB server-ID space");
  require(!pbSpace.uses_server_id_space && pbSpace.client_id_is_authoritative,
          "Protobuf must be client-ID authoritative without OTB server-ID space");

  // 2) ClientDataService capabilities + resolveItemTypeByLookId across all 4 sources
  Services::ClientDataService cd;
  Domain::ItemType mappedItem;
  mappedItem.server_id = 1551u;
  mappedItem.client_id = 2551u;
  cd.getMutableItemDefinitionStore().setItems({mappedItem});

  cd.setDataSource(DS::OTB);
  require(cd.usesServerIdSpace() && !cd.usesClientIdAsItemId(),
          "ClientDataService OTB capability mismatch");
  require(cd.resolveItemTypeByLookId(1551u) != nullptr &&
              cd.resolveItemTypeByLookId(2551u) == nullptr,
          "OTB resolveItemTypeByLookId must resolve SID only");

  cd.setDataSource(DS::SRV);
  require(!cd.usesServerIdSpace() && !cd.usesClientIdAsItemId(),
          "ClientDataService SRV capability mismatch");
  require(cd.resolveItemTypeByLookId(1551u) != nullptr &&
              cd.resolveItemTypeByLookId(2551u) == nullptr,
          "SRV resolveItemTypeByLookId must resolve SID without DAT client fallback");

  for (const DS src : {DS::DAT, DS::Protobuf}) {
    cd.setDataSource(src);
    require(!cd.usesServerIdSpace() && cd.usesClientIdAsItemId(),
            "DAT/Protobuf capability mismatch");
    const auto *byCid = cd.resolveItemTypeByLookId(2551u);
    require(cd.resolveItemTypeByLookId(1551u) != nullptr &&
                byCid != nullptr && byCid->server_id == 1551u,
            "DAT/Protobuf resolveItemTypeByLookId must fall back to client_id");
  }

  // 3) Consistent technical-item classification across Services, Rendering, and UI
  Services::TechnicalItemRegistry reg;
  auto makeType = [](uint32_t sid, uint32_t cid) {
    Domain::ItemType t;
    t.server_id = sid;
    t.client_id = cid;
    return t;
  };
  auto checkAllPaths = [&](const Domain::ItemType &item,
                           const Services::ClientDataService *client,
                           T expected, const std::string &label) {
    require(Services::ClientDataService::classifyTechnicalItem(&item, client, &reg) == expected,
            label + " (ClientDataService)");
    require(Rendering::classifyTechnicalItem(&item, client, &reg) == expected,
            label + " (Rendering)");
    require(UI::Utils::resolveItemIndicator(&item, client, &reg) == expected,
            label + " (UI::Utils)");
  };

  cd.setDataSource(DS::OTB);
  checkAllPaths(makeType(459u, 469u), &cd, T::TechInvisibleStair, "OTB stair");
  checkAllPaths(makeType(460u, 470u), &cd, T::TechInvisibleWalkable, "OTB walkable");
  checkAllPaths(makeType(1548u, 2187u), &cd, T::TechInvisibleWall, "OTB wall");
  checkAllPaths(makeType(9999u, 39092u), &cd, T::TechPrimalLight, "OTB primal light");
  checkAllPaths(makeType(2187u, 3071u), &cd, T::None, "OTB wand of inferno");
  require(Services::ClientDataService::classifyTechnicalItemId(459u, &cd, &reg) ==
              T::TechInvisibleStair,
          "OTB raw ID 459 must match stair");
  require(Services::ClientDataService::classifyTechnicalItemId(2187u, &cd, &reg) ==
              T::None,
          "OTB raw ID 2187 must not match invisible wall");

  for (const std::optional<DS> src :
       std::array<std::optional<DS>, 4>{DS::SRV, DS::DAT, DS::Protobuf, std::nullopt}) {
    const Services::ClientDataService *ptr = nullptr;
    if (src.has_value()) {
      cd.setDataSource(*src);
      ptr = &cd;
    }
    checkAllPaths(makeType(469u, 469u), ptr, T::TechInvisibleStair, "ClientID stair");
    checkAllPaths(makeType(470u, 470u), ptr, T::TechInvisibleWalkable, "ClientID walkable");
    checkAllPaths(makeType(2187u, 2187u), ptr, T::TechInvisibleWall, "ClientID wall");
    checkAllPaths(makeType(39092u, 39092u), ptr, T::TechPrimalLight, "ClientID primal light");
    checkAllPaths(makeType(459u, 459u), ptr, T::None, "ClientID 459 must not match OTB stair");
    checkAllPaths(makeType(460u, 460u), ptr, T::None, "ClientID 460 must not match OTB walkable");
    checkAllPaths(makeType(1548u, 1548u), ptr, T::None, "ClientID 1548 must not match OTB wall");
    checkAllPaths(makeType(1548u, 9999u), ptr, T::None, "ClientID mode must ignore OTB SID 1548");
    require(Services::ClientDataService::classifyTechnicalItemId(2187u, ptr, &reg) ==
                T::TechInvisibleWall,
            "ClientID raw ID 2187 must match invisible wall");
    require(Services::ClientDataService::classifyTechnicalItemId(1548u, ptr, &reg) ==
                T::None,
            "ClientID raw ID 1548 must not match invisible wall");
    require(Services::ClientDataService::classifyTechnicalItemId(0u, ptr, &reg) == T::None,
            "Zero raw ID must classify as None");
  }
  const auto dummyType = makeType(469u, 469u);
  require(Services::ClientDataService::classifyTechnicalItem(nullptr, &cd, &reg) == T::None &&
              Services::ClientDataService::classifyTechnicalItem(&dummyType, &cd, nullptr) == T::None,
          "Null type or registry must classify as None");
  std::cout << "[PASS] ClientDataService ID-space & technical item classification\n";
}

void testClientCreatureRegistryDelegation() {
  Services::ClientDataService cd;

  IO::ClientItem citizen{};
  citizen.id = Domain::kDefaultUnknownCreatureOutfit.lookType;
  citizen.name = "Citizen";
  IO::ClientItem ratOutfit{};
  ratOutfit.id = 21u;
  ratOutfit.name = "Rat";
  cd.registerOutfitData(citizen);
  cd.registerOutfitData(ratOutfit);
  require(cd.getOutfitCount() == 2u && cd.getOutfitData(21u) != nullptr &&
              cd.getOutfits().size() == 2u &&
              std::ranges::any_of(cd.getOutfits(),
                                  [](const IO::ClientItem &o) {
                                    return o.id == 21u;
                                  }),
          "registerOutfitData must index outfits in flat and vector views");

  citizen.name = "CitizenUpdated";
  cd.registerOutfitData(citizen);
  require(cd.getOutfitCount() == 2u &&
              cd.getOutfitData(citizen.id)->name == "CitizenUpdated" &&
              cd.getOutfits().size() == 2u &&
              std::ranges::any_of(cd.getOutfits(),
                                  [&](const IO::ClientItem &o) {
                                    return o.id == citizen.id &&
                                           o.name == "CitizenUpdated";
                                  }),
          "Re-registering an existing outfit ID must update in place without duplicates");

  Services::ClientCreatureRegistry directRegistry;
  IO::ClientItem oldOutfit{};
  oldOutfit.id = 21u;
  oldOutfit.name = "Old";
  IO::ClientItem newOutfit{};
  newOutfit.id = 21u;
  newOutfit.name = "New";
  IO::ClientItem highOutfit{};
  highOutfit.id = 70000u;
  highOutfit.name = "High";
  directRegistry.setOutfits({oldOutfit, newOutfit, highOutfit});
  require(directRegistry.getOutfits().size() == 2u &&
              directRegistry.getOutfitData(21u) != nullptr &&
              directRegistry.getOutfitData(21u)->name == "New" &&
              directRegistry.getOutfitData(70000u) != nullptr &&
              directRegistry.getOutfitData(70000u)->name == "High" &&
              std::ranges::any_of(directRegistry.getOutfits(),
                                  [](const IO::ClientItem &o) {
                                    return o.id == 21u && o.name == "New";
                                  }) &&
              std::ranges::any_of(directRegistry.getOutfits(),
                                  [](const IO::ClientItem &o) {
                                    return o.id == 70000u && o.name == "High";
                                  }),
          "ClientCreatureRegistry::setOutfits must deduplicate last-wins and preserve overflow IDs");

  Domain::CreatureType ratDef;
  ratDef.name = "Rat";
  ratDef.outfit.lookType = 21u;
  require(cd.upsertCreatureType(ratDef, true) != nullptr, "Upsert Rat failed");

  Domain::CreatureType badDef;
  badDef.name = "BadLook";
  badDef.outfit.lookType = 9999u;
  const auto *storedBad = cd.upsertCreatureType(badDef, false);
  require(storedBad != nullptr &&
              storedBad->outfit.lookType == Domain::kDefaultUnknownCreatureOutfit.lookType,
          "Invalid outfit lookType must sanitize to default citizen outfit");
  require(cd.getCreatureType("rat", false) != nullptr &&
              cd.getCreatureType("rat", true) == nullptr &&
              cd.findCreatureTypeAnyKind("RAT") != nullptr,
          "Case-insensitive creature lookup mismatch");

  const uint64_t epochBeforeMissing = cd.getCatalogEpoch();
  require(cd.addMissingCreatureType("GhostNpc", true) != nullptr &&
              cd.getCatalogEpoch() > epochBeforeMissing,
          "Inserting missing creature must bump catalog epoch");
  const uint64_t epochAfterInsert = cd.getCatalogEpoch();
  require(cd.addMissingCreatureType("ghostnpc", true) != nullptr &&
              cd.getCatalogEpoch() == epochAfterInsert &&
              cd.hasMissingCreatureTypes() &&
              cd.getMissingCreatureTypes().size() == 1u,
          "Duplicate missing creature must return existing entry without bumping epoch");

  cd.clear();
  require(cd.getCreatures().empty() && cd.getOutfitCount() == 0u &&
              cd.getOutfits().empty() && !cd.hasMissingCreatureTypes() &&
              cd.usesServerIdSpace(),
          "ClientDataService::clear must reset creature/outfit registry and data source");
  std::cout << "[PASS] ClientDataService ClientCreatureRegistry delegation\n";
}

} // namespace

TME_TEST_MAIN(TileIndicatorTests) {
  try {
    testIndicatorVisualMetadata();
    testBitmapMasks();
    testTechnicalItemRegistryDefaults();
    testTechnicalItemRegistryConfigRoundTrip();
    testComputeViewKeyInvariance();
    testItemRenderInvalidAndGroundlessBlocking();
    testClientDataIdSpaceAndTechnicalClassification();
    testClientCreatureRegistryDelegation();
    std::cout << "TileIndicatorTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TileIndicatorTests FAILED: " << e.what() << '\n';
    return 1;
  }
}
