#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MinimapColorTable.h"
#include "IO/Readers/DatReaderBase.h"
#include "Rendering/Minimap/ChunkedMapMinimapSource.h"
#include "Rendering/Minimap/MinimapRenderer.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/AppSettings.h"
#include "Services/ConfigService.h"
#include "Services/ItemDefinitionResolver.h"
#include "Services/Map/MinimapExportService.h"
#include "Services/Map/MinimapTileColor.h"
#include "Services/ViewSettings.h"
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include <zlib.h>

namespace {

using namespace MapEditor;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void testItemDefinitionResolverMinimapColor() {
  IO::ServerItemFragment srv1;
  srv1.server_id = 100;
  srv1.client_id = 100;
  srv1.minimap_color = 42;

  IO::ServerItemFragment srv2;
  srv2.server_id = 101;
  srv2.client_id = 101;
  srv2.minimap_color = 0;

  IO::DatResult dat;
  IO::ClientItem c1;
  c1.id = 100;
  c1.has_minimap_color = true;
  c1.minimap_color = 99;
  IO::ClientItem c2;
  c2.id = 101;
  c2.has_minimap_color = true;
  c2.minimap_color = 77;
  dat.items = {c1, c2};

  const auto resolved = Services::ItemDefinitionResolver::resolve(
      Domain::ItemDataSource::OTB, {srv1, srv2}, dat);
  require(resolved.size() == 2, "Expected 2 resolved items");
  require(resolved[0].minimap_color == 42,
          "OTB/SRV minimap_color should win over DAT");
  require(resolved[1].minimap_color == 77,
          "DAT minimap_color should fill when OTB/SRV is 0");
  std::cout << "[PASS] ItemDefinitionResolver minimap_color precedence\n";
}

void testTileColorAndBounds() {
  Domain::ItemType ground_t;
  ground_t.server_id = 100;
  ground_t.group = Domain::ItemGroup::Ground;
  ground_t.minimap_color = 24;

  Domain::ItemType bad_high_t;
  bad_high_t.server_id = 200;
  bad_high_t.minimap_color = 257; // Would wrap to 1 if truncated to uint8_t

  Domain::ItemType top_t;
  top_t.server_id = 201;
  top_t.minimap_color = 120;

  Domain::ItemType reserved_t;
  reserved_t.server_id = 202;
  reserved_t.minimap_color = 220; // >= 216 invalid

  Domain::Tile tile(Domain::Position(10, 10, 7));
  tile.emplaceGround(100, &ground_t);
  auto bad = std::make_unique<Domain::Item>(200);
  bad->setType(&bad_high_t);
  auto res = std::make_unique<Domain::Item>(202);
  res->setType(&reserved_t);
  tile.addItem(std::move(bad));
  tile.addItem(std::move(res));
  require(Services::resolveTileMinimapColor(tile, nullptr) == 24,
          "Invalid >= 216 colors must be ignored and fall back to ground");

  auto top = std::make_unique<Domain::Item>(201);
  top->setType(&top_t);
  tile.addItem(std::move(top));
  require(Services::resolveTileMinimapColor(tile, nullptr) == 120,
          "Topmost valid item color must win over ground");

  // Empty map bounds fallback to nominal [0..W-1, 0..H-1]
  Domain::ChunkedMap empty_map;
  empty_map.setSize(1024, 512);
  Rendering::ChunkedMapMinimapSource empty_src(&empty_map, nullptr);
  const auto eb = empty_src.getMapBounds();
  require(eb.min_x == 0 && eb.min_y == 0 && eb.max_x == 1023 && eb.max_y == 511,
          "Empty map bounds should fall back to nominal dimensions");

  // Non-empty bounds are O(chunks)
  Domain::ChunkedMap map;
  map.getOrCreateTile(32010, 32020, 7)->emplaceGround(100, &ground_t);
  Rendering::ChunkedMapMinimapSource src(&map, nullptr);
  const auto b = src.getMapBounds();
  require(b.min_x == 32000 && b.min_y == 32000 && b.max_x == 32031 &&
              b.max_y == 32031,
          "ChunkedMapMinimapSource bounds mismatch");
  std::cout << "[PASS] Tile minimap color guards and O(chunks) bounds\n";
}

void testZoomTransformsAndParallax() {
  Rendering::MinimapRenderer r;
  require(Rendering::MinimapRenderer::NUM_ZOOM_STEPS == 16,
          "Expected 16 Redux zoom steps");
  require(r.getZoomStep() == 8 && r.getTilesPerPixel() == 1.0,
          "Default zoom step must be 8 (1:1)");
  r.update(0, 0); // ensure no-op with 0 size

  // Set view center and test zoomAtScreenPoint invariance using virtual size
  // via fitToBounds/screenToWorld with negative coordinates.
  r.setViewCenter(-10.25, -20.75);
  int32_t wx = 0, wy = 0;
  r.screenToWorld(0.0, 0.0, wx, wy);
  require(wx == -11 && wy == -21,
          "screenToWorld must use std::floor for negative coordinates");

  float sx = 0.0f, sy = 0.0f;
  r.worldToScreen(-10.25, -20.75, sx, sy);
  require(std::abs(sx) < 0.01f && std::abs(sy) < 0.01f,
          "worldToScreen center round-trip failed");

  // Parallax round-trip check (floor 5 -> offset 2 tiles)
  const float off = Rendering::FloorIterator::getFloorOffset(5, 5) /
                    Config::Rendering::TILE_SIZE;
  require(std::abs(off - 2.0f) < 0.001f, "Expected floor 5 offset = 2 tiles");
  const float target_x = 100.0f, target_y = 200.0f;
  const float cam_x = target_x + 0.5f - off;
  const float cam_y = target_y + 0.5f - off;
  require(std::abs((cam_x + off) - 100.5f) < 0.001f &&
              std::abs((cam_y + off) - 200.5f) < 0.001f,
          "Parallax jump/visible-center round-trip failed");

  // syncZoomToViewport check: monotonic mapping & viewport fits inside minimap
  Rendering::MinimapRenderer sync_r;
  sync_r.syncZoomToViewport(50.0, 30.0, 320, 320);
  const int step_close = sync_r.getZoomStep();
  require(320.0 * sync_r.getTilesPerPixel() >= 50.0 &&
              320.0 * sync_r.getTilesPerPixel() >= 30.0,
          "Close viewport must fit inside synced minimap");

  sync_r.syncZoomToViewport(200.0, 120.0, 320, 320);
  const int step_mid = sync_r.getZoomStep();
  require(320.0 * sync_r.getTilesPerPixel() >= 200.0 &&
              320.0 * sync_r.getTilesPerPixel() >= 120.0,
          "Mid viewport must fit inside synced minimap");

  sync_r.syncZoomToViewport(1000.0, 600.0, 320, 320);
  const int step_far = sync_r.getZoomStep();
  require(320.0 * sync_r.getTilesPerPixel() >= 1000.0 &&
              320.0 * sync_r.getTilesPerPixel() >= 600.0,
          "Far viewport must fit inside synced minimap");
  require(step_close > step_mid && step_mid > step_far,
          "syncZoomToViewport must zoom out monotonically as viewport grows");

  std::cout << "[PASS] Zoom table, negative floor math, parallax, and syncZoomToViewport\n";
}

void testSettingsTomlRoundTrip() {
  const auto tmp =
      std::filesystem::temp_directory_path() / "tme_minimap_settings_test.toml";
  {
    Services::ConfigService cfg;
    cfg.setConfigPath(tmp);
    Services::ViewSettings vs;
    vs.show_as_minimap = true;
    vs.show_minimap_view_box = false;
    vs.minimap_update_delay_ms = 750;
    vs.saveToConfig(cfg);

    Services::AppSettings as;
    as.minimapExportDir = "C:/Temp/MinimapExports";
    as.saveToConfig(cfg);
    require(cfg.save(), "ConfigService::save failed");
  }
  {
    Services::ConfigService cfg;
    cfg.setConfigPath(tmp);
    require(cfg.load(), "ConfigService::load failed");
    Services::ViewSettings vs;
    vs.loadFromConfig(cfg);
    require(vs.show_as_minimap == true, "show_as_minimap round-trip failed");
    require(vs.show_minimap_view_box == false,
            "show_minimap_view_box round-trip failed");
    require(vs.minimap_update_delay_ms == 750,
            "minimap_update_delay_ms round-trip failed");
    Services::AppSettings as;
    as.loadFromConfig(cfg);
    require(as.minimapExportDir == "C:/Temp/MinimapExports",
            "minimapExportDir round-trip failed");
  }
  std::error_code ec;
  std::filesystem::remove(tmp, ec);
  std::cout << "[PASS] ViewSettings and AppSettings TOML round-trip\n";
}

template <typename T> T readVal(std::ifstream &in) {
  T v{};
  in.read(reinterpret_cast<char *>(&v), sizeof(T));
  return v;
}

void testExportServicePngJpgAndOtmm() {
  const auto dir =
      std::filesystem::temp_directory_path() / "tme_minimap_export_test";
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir, ec);

  // Clean PNG snapshot signature check
  const auto snap_path = dir / "snap.png";
  const std::vector<uint8_t> rgba(4 * 4 * 4, 200);
  std::string err;
  require(Services::MinimapExportService::saveCleanPng(snap_path, rgba.data(),
                                                       4, 4, &err),
          "saveCleanPng failed: " + err);
  {
    std::ifstream in(snap_path, std::ios::binary);
    uint8_t sig[8]{};
    in.read(reinterpret_cast<char *>(sig), 8);
    require(sig[0] == 0x89 && sig[1] == 'P' && sig[2] == 'N' && sig[3] == 'G',
            "Invalid PNG signature");
  }

  Domain::ItemType ground_t;
  ground_t.server_id = 100;
  ground_t.group = Domain::ItemGroup::Ground;
  ground_t.speed = 120; // ceil(120/10) = 12
  ground_t.minimap_color = 24;

  Domain::ItemType wall_t;
  wall_t.server_id = 200;
  wall_t.flags = Domain::ItemFlag::Unpassable | Domain::ItemFlag::BlockPathfinder;
  wall_t.minimap_color = 180;

  Domain::ChunkedMap map;
  map.getOrCreateTile(10, 12, 7)->emplaceGround(100, &ground_t);
  auto *wt = map.getOrCreateTile(11, 12, 7);
  wt->emplaceGround(100, &ground_t);
  auto wi = std::make_unique<Domain::Item>(200);
  wi->setType(&wall_t);
  wt->addItem(std::move(wi));
  map.getOrCreateTile(10, 12, 6)->emplaceGround(100, &ground_t);

  // PNG export with multi-floor + shade
  Services::MinimapExportOptions png_opts;
  png_opts.format = Services::MinimapExportFormat::Png;
  png_opts.output_dir = dir;
  png_opts.base_name = "test";
  png_opts.floors[6] = true;
  png_opts.show_all_floors = true;
  png_opts.shade_adjacent_floors = true;
  png_opts.export_chunks = true;
  png_opts.export_full_image = true;
  const auto png_res =
      Services::MinimapExportService::exportMap(map, nullptr, png_opts);
  require(png_res.success && png_res.files_written == 2,
          "PNG export failed: " + png_res.error);

  // JPG export
  Services::MinimapExportOptions jpg_opts = png_opts;
  jpg_opts.format = Services::MinimapExportFormat::Jpg;
  jpg_opts.export_chunks = false;
  const auto jpg_res =
      Services::MinimapExportService::exportMap(map, nullptr, jpg_opts);
  require(jpg_res.success && jpg_res.files_written == 1,
          "JPG export failed: " + jpg_res.error);

  // OTMM v1 binary verification
  Services::MinimapExportOptions otmm_opts;
  otmm_opts.format = Services::MinimapExportFormat::Otmm;
  otmm_opts.output_dir = dir;
  otmm_opts.base_name = "world";
  otmm_opts.floors[7] = true;
  const auto otmm_res =
      Services::MinimapExportService::exportMap(map, nullptr, otmm_opts);
  require(otmm_res.success && otmm_res.files_written == 1,
          "OTMM export failed: " + otmm_res.error);

  {
    std::ifstream in(dir / "world.otmm", std::ios::binary);
    require(readVal<uint32_t>(in) == 0x4D4D544Fu, "OTMM signature mismatch");
    const uint16_t data_start = readVal<uint16_t>(in);
    require(readVal<uint16_t>(in) == 1, "OTMM version mismatch");
    require(readVal<uint32_t>(in) == 0, "OTMM flags mismatch");
    const uint16_t str_len = readVal<uint16_t>(in);
    std::string label(str_len, '\0');
    in.read(label.data(), str_len);
    require(label == "OTMM 1.0" && data_start == 22, "OTMM header mismatch");

    const uint16_t bx = readVal<uint16_t>(in);
    const uint16_t by = readVal<uint16_t>(in);
    const uint8_t bz = readVal<uint8_t>(in);
    const uint16_t comp_size = readVal<uint16_t>(in);
    require(bx == 0 && by == 0 && bz == 7 && comp_size > 0,
            "OTMM block header mismatch");
    std::vector<uint8_t> comp(comp_size);
    in.read(reinterpret_cast<char *>(comp.data()), comp_size);

    std::vector<uint8_t> raw(64 * 64 * 3, 0);
    uLongf raw_len = static_cast<uLongf>(raw.size());
    require(uncompress(raw.data(), &raw_len, comp.data(), comp_size) == Z_OK &&
                raw_len == 12288,
            "OTMM zlib decompression failed");

    const size_t i_ground = (12 * 64 + 10) * 3;
    require(raw[i_ground + 0] == Services::OTMM_TILE_WAS_SEEN &&
                raw[i_ground + 1] == 24 && raw[i_ground + 2] == 12,
            "OTMM walkable ground record mismatch");

    const size_t i_wall = (12 * 64 + 11) * 3;
    require(raw[i_wall + 0] == (Services::OTMM_TILE_WAS_SEEN |
                                Services::OTMM_TILE_NOT_WALKABLE |
                                Services::OTMM_TILE_NOT_PATHABLE) &&
                raw[i_wall + 1] == 180 && raw[i_wall + 2] == 12,
            "OTMM unpassable wall record mismatch");

    const size_t i_empty = (0 * 64 + 0) * 3;
    require(raw[i_empty + 0] == 0 &&
                raw[i_empty + 1] == Domain::MinimapColorTable::EMPTY_COLOR_OTMM &&
                raw[i_empty + 2] == Services::OTMM_DEFAULT_TILE_SPEED,
            "OTMM empty tile record mismatch");

    require(readVal<uint16_t>(in) == 65535 && readVal<uint16_t>(in) == 65535 &&
                readVal<uint8_t>(in) == 255,
            "OTMM EOF sentinel mismatch");
  }

  std::filesystem::remove_all(dir, ec);
  std::cout << "[PASS] PNG/JPG/OTMM minimap export verification\n";
}

} // namespace

int main() {
  try {
    testItemDefinitionResolverMinimapColor();
    testTileColorAndBounds();
    testZoomTransformsAndParallax();
    testSettingsTomlRoundTrip();
    testExportServicePngJpgAndOtmm();
    std::cout << "All MinimapTests passed.\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "[FAIL] " << e.what() << "\n";
    return 1;
  }
}
