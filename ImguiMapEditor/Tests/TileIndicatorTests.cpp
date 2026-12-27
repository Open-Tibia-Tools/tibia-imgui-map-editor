#include "Core/TileIndicatorTypes.h"
#include "Domain/FormatRules.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Tile/ChunkRenderingStrategy.h"
#include "Rendering/Tile/TileIndicatorEmitter.h"
#include "Services/ConfigService.h"
#include "Services/TechnicalItemRegistry.h"
#include "Services/ViewSettings.h"

#include <array>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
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
      T::InvalidZone,          T::ZonePZ,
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
  require(reg.classify(9999, 39092, true) == T::TechPrimalLight,
          "OTB CID 39092 -> TechPrimalLight fallback");
  require(reg.classify(100, 100, true) == T::None, "Non-tech OTB item -> None");

  require(reg.isInvisibleWall(1548, 0, true), "1548 must be invisible wall");
  require(!reg.isInvisibleWall(459, 0, true), "459 must not be invisible wall");

  // Protobuf mode (hasOtb = false): matches clientIds
  require(reg.classify(0, 469, false) == T::TechInvisibleStair,
          "Protobuf CID 469 -> TechInvisibleStair");
  for (uint32_t cid : {470u, 17970u, 20028u, 34168u}) {
    require(reg.classify(0, cid, false) == T::TechInvisibleWalkable,
            "Protobuf CID -> TechInvisibleWalkable");
  }
  require(reg.classify(0, 2187, false) == T::TechInvisibleWall,
          "Protobuf CID 2187 -> TechInvisibleWall");
  require(reg.isInvisibleWall(0, 2187, false),
          "Protobuf CID 2187 must be invisible wall");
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

  Services::TechnicalItemRegistry writer;
  writer.setCategoryIds(T::TechInvisibleStair, {777, 778}, {888});
  // Explicit empty override must survive round-trip instead of reverting.
  writer.setCategoryIds(T::TechPrimalLight, {}, {});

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

  // P0-07 / P0-15 / P1-27: RenderParityFlags & use_wall_hook_fallback affect view_key.
  Domain::RenderParityFlags canary_flags{};
  canary_flags.fluid_mapping = Domain::FluidMapping::Canary;
  const uint64_t vk_canary = Rendering::ChunkRenderingStrategy::computeViewKey(
      base, false, 0, canary_flags, true);
  require(vk_canary != baseKey,
          "fluid_mapping change must invalidate computeViewKey");

  Domain::RenderParityFlags dep_flags{};
  dep_flags.disallow_deprecated_items = true;
  require(Rendering::ChunkRenderingStrategy::computeViewKey(
              base, false, 0, dep_flags, true) != baseKey,
          "disallow_deprecated_items must invalidate computeViewKey");

  const uint64_t vk_hook_off_explicit =
      Rendering::ChunkRenderingStrategy::computeViewKey(
          base, false, 0, Domain::RenderParityFlags{}, false);
  require(vk_hook_off_explicit != baseKey,
          "use_wall_hook_fallback toggle must invalidate computeViewKey");

  Services::ViewSettings hook_off = base;
  hook_off.use_wall_hook_fallback = false;
  require(Rendering::ChunkRenderingStrategy::computeViewKey(hook_off, false) ==
              vk_hook_off_explicit,
          "ViewSettings::use_wall_hook_fallback must propagate to default computeViewKey");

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

  // ViewSettings ConfigService round-trip for lifo_equal_top_order_hint & use_wall_hook_fallback
  const auto vs_path =
      std::filesystem::temp_directory_path() / "tme_view_settings_parity_test.toml";
  std::error_code ec;
  std::filesystem::remove(vs_path, ec);
  {
    Services::ViewSettings writer_vs{};
    writer_vs.use_wall_hook_fallback = false;
    writer_vs.lifo_equal_top_order_hint = true;
    Services::ConfigService cfg;
    cfg.setConfigPath(vs_path);
    writer_vs.saveToConfig(cfg);
    require(cfg.save(), "Failed to save temp ViewSettings config");
  }
  {
    Services::ViewSettings reader_vs{};
    Services::ConfigService cfg;
    cfg.setConfigPath(vs_path);
    require(cfg.load(), "Failed to reload temp ViewSettings config");
    reader_vs.loadFromConfig(cfg);
    require(!reader_vs.use_wall_hook_fallback &&
                reader_vs.lifo_equal_top_order_hint,
            "ViewSettings must persist view.use_wall_hook_fallback and view.lifo_equal_top_order_hint");
  }
  std::filesystem::remove(vs_path, ec);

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
                 T::InvalidItem, T::InvalidZone}) {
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

} // namespace

int main() {
  try {
    testIndicatorVisualMetadata();
    testBitmapMasks();
    testTechnicalItemRegistryDefaults();
    testTechnicalItemRegistryConfigRoundTrip();
    testComputeViewKeyInvariance();
    testItemRenderInvalidAndGroundlessBlocking();
    std::cout << "TileIndicatorTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TileIndicatorTests FAILED: " << e.what() << '\n';
    return 1;
  }
}
