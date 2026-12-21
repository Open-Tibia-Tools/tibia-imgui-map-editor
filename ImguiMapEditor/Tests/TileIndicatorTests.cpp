#include "Core/TileIndicatorTypes.h"
#include "Rendering/Tile/ChunkRenderingStrategy.h"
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

  std::cout << "[PASS] ChunkRenderingStrategy::computeViewKey invariance\n";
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
    std::cout << "TileIndicatorTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TileIndicatorTests FAILED: " << e.what() << '\n';
    return 1;
  }
}
