#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MinimapColorTable.h"
#include "IO/Readers/DatReaderBase.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Minimap/MinimapRenderer.h"
#include "Core/FloorIterator.h"
#include "Domain/SelectionSettings.h"
#include "Presentation/MenuBarActionRegistrar.h"
#include "Rendering/Minimap/MinimapLruPageTable.h"
#include "Services/AppSettings.h"
#include "Services/ConfigService.h"
#include "Services/ItemDefinitionResolver.h"
#include "Services/Map/MinimapExportService.h"
#include "Services/Map/MinimapTileColor.h"
#include "Services/ViewSettings.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Map/MapPanel.h"
#include "UI/Map/MapViewCamera.h"
#include "UI/Windows/MinimapWindow.h"
#include "Tests/TestEntry.h"
#include <limits>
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

void testTileMinimapColor() {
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

  std::cout << "[PASS] Tile minimap color guards\n";
}

void testZoomTransformsAndParallax() {
  Rendering::MinimapRenderer r;
  require(Rendering::MinimapRenderer::NUM_ZOOM_STEPS == 16,
          "Expected 16 Redux zoom steps");
  require(r.getZoomStep() == 8 && r.getTilesPerPixel() == 1.0,
          "Default zoom step must be 8 (1:1)");
  Rendering::GpuFrameContext empty_frame;
  r.update(empty_frame, 0, 0); // ensure no-op with 0 size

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
  const float off = Core::FloorIterator::getFloorOffset(5, 5) /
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

void testMapViewCameraParallaxAndClamping() {
  // 1. Unbounded floor 0 centering (offset = 7 tiles -> camera_pos = -3.5)
  UI::MapViewCamera cam;
  cam.setViewport(glm::vec2(0.0f, 0.0f), glm::vec2(800.0f, 600.0f));
  cam.setZoom(1.0f);
  cam.centerOnTile(Domain::Position(3, 3, 0));
  require(cam.getCurrentFloor() == 0, "Expected floor 0");
  require(std::abs(cam.getCameraPosition().x - (-3.5f)) < 0.001f &&
              std::abs(cam.getCameraPosition().y - (-3.5f)) < 0.001f,
          "Unbounded floor 0 centerOnTile must not clamp camera_pos to 0");
  require(cam.screenToTile(glm::vec2(400.0f, 300.0f)) ==
              Domain::Position(3, 3, 0),
          "Unbounded floor 0 screenToTile center mismatch");
  require(cam.getCameraCenter() == Domain::Position(3, 3, 0),
          "Unbounded floor 0 getCameraCenter must include parallax offset");

  // 2. Bounded floor 0 centering reaches NW edge [0,0] and interior tile [14,11]
  cam.setMapBounds(200, 200);
  cam.centerOnTile(Domain::Position(3, 3, 0));
  const glm::vec2 nw_px = cam.tileToScreen(Domain::Position(0, 0, 0));
  require(std::abs(nw_px.x) < 0.01f && std::abs(nw_px.y) < 0.01f &&
              cam.screenToTile(glm::vec2(0.0f, 0.0f)) == Domain::Position(0, 0, 0),
          "Bounded floor 0 centerOnTile must reach NW edge");
  cam.centerOnTile(Domain::Position(14, 11, 0));
  require(cam.screenToTile(glm::vec2(400.0f, 300.0f)) ==
              Domain::Position(14, 11, 0),
          "Bounded floor 0 interior centerOnTile must center (14,11,0)");

  // 3. Small-map clamping across all floors z = 0..15 keeps visible center at (50, 50)
  UI::MapViewCamera small_cam;
  small_cam.setViewport(glm::vec2(0.0f, 0.0f), glm::vec2(800.0f, 600.0f));
  small_cam.setZoom(0.15f); // 166.7 x 125 visible tiles > 100 x 100 map bounds
  small_cam.setMapBounds(100, 100);
  for (int16_t z = 0; z <= 15; ++z) {
    small_cam.setCurrentFloor(z);
    small_cam.setCameraPosition(50.0f, 50.0f);
    const float off = Core::FloorIterator::getFloorOffset(z, z) /
                      Config::Rendering::TILE_SIZE;
    const float vis_x = small_cam.getCameraPosition().x + off;
    const float vis_y = small_cam.getCameraPosition().y + off;
    require(std::abs(vis_x - 50.0f) < 0.001f &&
                std::abs(vis_y - 50.0f) < 0.001f,
            "Small-map clamp must center visible world coords on floor " +
                std::to_string(z));
  }

  // 4. setZoom() re-clamps camera position against map bounds when zooming out
  UI::MapViewCamera zoom_cam;
  zoom_cam.setViewport(glm::vec2(0.0f, 0.0f), glm::vec2(800.0f, 600.0f));
  zoom_cam.setMapBounds(200, 200);
  zoom_cam.setZoom(2.0f);
  zoom_cam.centerOnTile(Domain::Position(7, 7, 7)); // half_vp=(6.25,4.6875)
  zoom_cam.setZoom(1.0f); // half_vp=(12.5,9.375) -> must clamp to (12.5,9.375)
  require(std::abs(zoom_cam.getCameraPosition().x - 12.5f) < 0.001f &&
              std::abs(zoom_cam.getCameraPosition().y - 9.375f) < 0.001f,
          "setZoom() must re-clamp camera inside map bounds");
  std::cout << "[PASS] MapViewCamera parallax centering and floor-aware clamping\n";
}

void testHierarchicalFloorAndSuperchunkVersions() {
  Domain::ItemType ground_t;
  ground_t.server_id = 100;
  ground_t.group = Domain::ItemGroup::Ground;
  ground_t.minimap_color = 24;

  Domain::ChunkedMap map;
  const uint64_t id_before_clear = map.getInstanceId();
  const uint64_t f7_0 = map.getFloorContentVersion(7);
  const uint64_t f6_0 = map.getFloorContentVersion(6);

  map.getOrCreateTile(10, 10, 7)->emplaceGround(100, &ground_t);
  const uint64_t f7_1 = map.getFloorContentVersion(7);
  const uint64_t sc00_1 = map.getSuperchunkContentVersion(0, 0, 7);
  require(f7_1 > f7_0, "Floor 7 version must increment on tile edit");
  require(sc00_1 > 0u, "Superchunk (0,0) version must be non-zero");
  require(map.getFloorContentVersion(6) == f6_0,
          "Untouched floor 6 version must not change");
  require(map.getSuperchunkContentVersion(1, 0, 7) == 0u,
          "Untouched superchunk (1,0) must remain unallocated");

  map.getOrCreateTile(10, 10, 7)->emplaceGround(100, &ground_t);
  const uint64_t f7_2 = map.getFloorContentVersion(7);
  const uint64_t sc00_2 = map.getSuperchunkContentVersion(0, 0, 7);
  require(f7_2 > f7_1 && sc00_2 > sc00_1,
          "Floor and superchunk versions must increment on repeat edit");

  (void)map.removeTile(10, 10, 7);
  require(map.getFloorContentVersion(7) > f7_2 &&
              map.getSuperchunkContentVersion(0, 0, 7) > sc00_2,
          "removeTile must bump floor and superchunk versions");

  const uint64_t f7_3 = map.getFloorContentVersion(7);
  const uint64_t sc00_3 = map.getSuperchunkContentVersion(0, 0, 7);
  const uint64_t ov_0 = map.getFloorOverflowContentVersion(7);
  map.getOrCreateTile(-10, -10, 7)->emplaceGround(100, &ground_t);
  map.getOrCreateTile(70000, 70000, 7)->emplaceGround(100, &ground_t);
  require(map.getFloorContentVersion(7) > f7_3 &&
              map.getFloorOverflowContentVersion(7) > ov_0,
          "Overflow coords must bump floor and overflow versions");
  require(map.getSuperchunkContentVersion(0, 0, 7) == sc00_3,
          "Overflow coord edits must NOT bump flat superchunk (0,0)");

  map.clear();
  require(map.getInstanceId() != id_before_clear,
          "ChunkedMap::clear() must rotate instance_id_ to prevent ABA cache reuse");
  map.getOrCreateTile(10, 10, 7)->emplaceGround(100, &ground_t);
  require(map.getSuperchunkContentVersion(0, 0, 7) > sc00_3,
          "Superchunk version must stay strictly monotonic across ChunkedMap::clear()");
  std::cout << "[PASS] Hierarchical floor/superchunk versions and map ID rotation\n";
}

void testFloorDivEdgeCases() {
  constexpr int32_t kMin = std::numeric_limits<int32_t>::min();
  require(Domain::floorDivChunk(kMin) == -67108864, "floorDivChunk(INT32_MIN)");
  require(Domain::floorDivChunk(kMin + 1) == -67108864,
          "floorDivChunk(INT32_MIN + 1)");
  require(Domain::floorDivChunk(-1) == -1 && Domain::floorDivChunk(-32) == -1 &&
              Domain::floorDivChunk(-33) == -2 && Domain::floorDivChunk(0) == 0 &&
              Domain::floorDivChunk(31) == 0 && Domain::floorDivChunk(32) == 1,
          "floorDivChunk negative/positive boundaries");
  require(Rendering::minimapFloorDiv(kMin, 512) == -4194304 &&
              Rendering::minimapFloorDiv(kMin + 1, 512) == -4194304 &&
              Rendering::minimapFloorDiv(-512, 512) == -1 &&
              Rendering::minimapFloorDiv(-513, 512) == -2,
          "minimapFloorDiv INT32_MIN/negative boundaries");
  std::cout << "[PASS] Overflow-safe floorDiv edge cases\n";
}

void testMinimapWindowCameraAndFloorSync() {
  Domain::ChunkedMap map;
  map.setSize(500, 500);
  Services::ViewSettings vs;
  vs.show_minimap_window = true;

  UI::MapViewCamera main_cam;
  main_cam.setViewport(glm::vec2(0.0f, 0.0f), glm::vec2(800.0f, 600.0f));
  main_cam.setZoom(1.0f);
  main_cam.setMapBounds(500, 500);

  TestHarness::ScopedHeadlessImGui imgui(ImVec2(800.0f, 600.0f));
  ImGuiIO &io = ImGui::GetIO();

  UI::MinimapWindow mm;
  mm.setViewSettings(&vs);
  mm.setMap(&map, nullptr);

  auto syncFromMainCam = [&]() {
    const int16_t f = static_cast<int16_t>(main_cam.getCurrentFloor());
    const float off = Core::FloorIterator::getFloorOffset(f, f) /
                      Config::Rendering::TILE_SIZE;
    const glm::vec2 pos = main_cam.getCameraPosition();
    mm.syncWithCamera(pos.x + off, pos.y + off, f, 25.0f, 18.75f);
  };

  int32_t jumped_x = -1, jumped_y = -1;
  int16_t jumped_z = -1;
  mm.setViewportSyncCallback([&](int32_t x, int32_t y, int16_t z) {
    jumped_x = x;
    jumped_y = y;
    jumped_z = z;
    main_cam.centerOnTile(Domain::Position(x, y, z));
    syncFromMainCam();
  });

  // 1. Initial sync tracks XY and floor (7 -> 5 -> 10)
  mm.syncWithCamera(100.5f, 100.5f, 7, 25.0f, 18.75f);
  require(mm.getRenderer().getCenterX() == 100.5 &&
              mm.getRenderer().getCenterY() == 100.5 &&
              mm.getRenderer().getFloor() == 7,
          "Initial minimap sync mismatch");
  mm.syncWithCamera(100.5f, 100.5f, 5, 25.0f, 18.75f);
  require(mm.getRenderer().getFloor() == 5, "Minimap must track floor 7 -> 5");
  mm.syncWithCamera(100.5f, 100.5f, 10, 25.0f, 18.75f);
  require(mm.getRenderer().getFloor() == 10, "Minimap must track floor 5 -> 10");

  auto renderFrame = [&]() {
    TestHarness::runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
      ImGui::SetNextWindowSize(ImVec2(320.0f, 340.0f));
      mm.render(&vs.show_minimap_window);
    });
  };

  renderFrame();
  io.AddMousePosEvent(160.0f, 190.0f);
  renderFrame();

  // 2. Scroll wheel zoom adjusts zoom without permanently disabling follow mode
  io.AddMouseWheelEvent(0.0f, 1.0f);
  renderFrame();
  require(mm.getRenderer().getZoomStep() == 9 &&
              mm.getRenderer().getFloor() == 10,
          "Wheel up on minimap must zoom in while keeping floor synced");
  mm.syncWithCamera(140.5f, 150.5f, 10, 25.0f, 18.75f);
  require(std::abs(mm.getRenderer().getCenterX() - 140.5) < 0.01 &&
              std::abs(mm.getRenderer().getCenterY() - 150.5) < 0.01,
          "Main camera movement must resume tracking after minimap wheel zoom");

  // 3. Ctrl+Wheel peeks floor independently; moving main camera resumes floor sync
  io.AddKeyEvent(ImGuiMod_Ctrl, true);
  io.AddMouseWheelEvent(0.0f, -1.0f);
  renderFrame();
  io.AddKeyEvent(ImGuiMod_Ctrl, false);
  renderFrame();
  require(mm.getRenderer().getFloor() == 9,
          "Ctrl+Wheel down must step minimap floor higher (10 -> 9)");
  mm.syncWithCamera(140.5f, 150.5f, 10, 25.0f, 18.75f);
  require(mm.getRenderer().getFloor() == 9,
          "Floor peek must persist while main camera stays still");
  mm.syncWithCamera(145.5f, 150.5f, 10, 25.0f, 18.75f);
  require(mm.getRenderer().getFloor() == 10,
          "Moving main camera must resume minimap floor tracking");

  // 4. Interior & border LMB click sync via authoritative post-clamp camera
  io.AddKeyEvent(ImGuiMod_Ctrl, true);
  io.AddMouseWheelEvent(0.0f, 1.0f);
  renderFrame();
  io.AddKeyEvent(ImGuiMod_Ctrl, false);
  renderFrame();
  require(mm.getRenderer().getFloor() == 11,
          "Precondition: minimap peeking floor 11");
  io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
  renderFrame();
  io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
  renderFrame();
  require(jumped_z == 11 && mm.getRenderer().getFloor() == 11 &&
              std::abs(mm.getRenderer().getCenterX() - (jumped_x + 0.5)) < 0.01 &&
              std::abs(mm.getRenderer().getCenterY() - (jumped_y + 0.5)) < 0.01,
          "LMB jump must update main camera and re-center following minimap");

  // Border click inside [0..12, 0..9] on floor 0 (with the full-height canvas
  // in the 300x320 FirstUseEver window, mouse (160,190) lands slightly SE of
  // canvas center).
  mm.getRenderer().setViewCenter(0.0, 0.0);
  mm.getRenderer().setFloor(0);
  io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
  renderFrame();
  io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
  renderFrame();
  require(jumped_x >= 0 && jumped_x < 12 && jumped_y >= 0 && jumped_y < 9 &&
              jumped_z == 0,
          "Precondition: border click must land inside NW clamped zone");
  require(std::abs(mm.getRenderer().getCenterX() - 12.5) < 0.05 &&
              std::abs(mm.getRenderer().getCenterY() - 9.375) < 0.05 &&
              mm.getRenderer().getFloor() == 0,
          "Border LMB jump must snap minimap to clamped camera center, not raw click");

  // 5. No-op wheel/floor at clamped bounds must NOT detach auto-follow
  mm.syncWithCamera(100.5f, 100.5f, 0, 25.0f, 18.75f);
  io.AddKeyEvent(ImGuiMod_Ctrl, true);
  io.AddMouseWheelEvent(0.0f, -1.0f);
  renderFrame();
  io.AddKeyEvent(ImGuiMod_Ctrl, false);
  renderFrame();
  mm.getRenderer().setZoomStep(Rendering::MinimapRenderer::NUM_ZOOM_STEPS - 1);
  io.AddMouseWheelEvent(0.0f, 1.0f);
  renderFrame();
  Domain::MinimapViewState clamped_state;
  mm.saveState(clamped_state);
  require(clamped_state.detach_axes == Domain::MinimapDetachAxis::None,
          "Clamped floor/zoom wheel no-op must not detach auto-follow");

  // 6. Tab switch saveState/restoreState + MMB-pan detach + auto_follow=false persistence
  Domain::MinimapViewState tab_a;
  mm.syncWithCamera(100.5f, 100.5f, 7, 25.0f, 18.75f);
  mm.saveState(tab_a);
  mm.syncWithCamera(300.5f, 350.5f, 12, 25.0f, 18.75f);
  mm.restoreState(tab_a);
  mm.syncWithCamera(108.5f, 112.5f, 5, 25.0f, 18.75f);
  require(std::abs(mm.getRenderer().getCenterX() - 108.5) < 0.01 &&
              std::abs(mm.getRenderer().getCenterY() - 112.5) < 0.01 &&
              mm.getRenderer().getFloor() == 5,
          "restoreState must immediately sync when tab camera/floor shifted");

  io.AddMousePosEvent(160.0f, 190.0f);
  renderFrame();
  io.AddMouseButtonEvent(ImGuiMouseButton_Middle, true);
  renderFrame();
  io.AddMousePosEvent(180.0f, 190.0f);
  renderFrame();
  io.AddMouseButtonEvent(ImGuiMouseButton_Middle, false);
  renderFrame();
  Domain::MinimapViewState pan_state;
  mm.saveState(pan_state);
  require(Domain::hasMinimapDetach(pan_state.detach_axes,
                                   Domain::MinimapDetachAxis::Pan),
          "MMB drag must mark Pan detach axis");

  pan_state.auto_follow_camera = false;
  pan_state.center_x = 200.5;
  pan_state.center_y = 210.5;
  mm.restoreState(pan_state);
  mm.syncWithCamera(320.5f, 330.5f, 9, 25.0f, 18.75f);
  require(std::abs(mm.getRenderer().getCenterX() - 200.5) < 0.01 &&
              std::abs(mm.getRenderer().getCenterY() - 210.5) < 0.01,
          "auto_follow_camera=false must stay pinned when main camera moves");

  // 7. Restoring an uninitialized tab resets zoom_step and show_all_floors
  mm.getRenderer().setZoomStep(2);
  mm.getRenderer().setShowAllFloors(false);
  Domain::MinimapViewState fresh_tab;
  mm.restoreState(fresh_tab);
  require(mm.getRenderer().getZoomStep() ==
                  Rendering::MinimapRenderer::DEFAULT_ZOOM_STEP &&
              mm.getRenderer().isShowAllFloors(),
          "restoreState(uninitialized) must reset zoom_step and show_all_floors");

  std::cout << "[PASS] MinimapWindow camera/floor sync, wheel zoom, floor peek & tab restore\n";
}

void testMenuBarCameraAndFloorSsot() {
  Services::ViewSettings vs;
  Domain::SelectionSettings sel;
  UI::MapPanel map_panel;
  map_panel.setViewSettings(vs);
  map_panel.setCurrentFloor(7);
  map_panel.setZoom(1.0f);

  Presentation::MenuBarCallbacks cbs;
  Presentation::MenuBarActionRegistrar reg(
      {.view_settings = vs, .selection_settings = sel, .callbacks = cbs, .map_panel = &map_panel});

  reg.findAction("ZOOM_IN")->execute();
  require(map_panel.getZoom() > 1.0f &&
              std::abs(vs.zoom - map_panel.getZoom()) < 0.001f,
          "MenuBar ZOOM_IN must update MapPanel and ViewSettings");
  reg.findAction("ZOOM_OUT")->execute();
  require(std::abs(map_panel.getZoom() - 1.0f) < 0.001f &&
              std::abs(vs.zoom - 1.0f) < 0.001f,
          "MenuBar ZOOM_OUT must update MapPanel and ViewSettings");
  reg.findAction("ZOOM_IN")->execute();
  reg.findAction("ZOOM_NORMAL")->execute();
  require(std::abs(map_panel.getZoom() - 1.0f) < 0.001f &&
              std::abs(vs.zoom - 1.0f) < 0.001f,
          "MenuBar ZOOM_NORMAL must reset MapPanel and ViewSettings");
  reg.findAction("FLOOR_4")->execute();
  require(map_panel.getCurrentFloor() == 4 && vs.current_floor == 4,
          "MenuBar FLOOR_4 must update MapPanel and ViewSettings");
  std::cout << "[PASS] MenuBarActionRegistrar camera/floor SSOT\n";
}

} // namespace

TME_TEST_MAIN(MinimapTests) {
  try {
    testItemDefinitionResolverMinimapColor();
    testTileMinimapColor();
    testZoomTransformsAndParallax();
    testSettingsTomlRoundTrip();
    testExportServicePngJpgAndOtmm();
    testMapViewCameraParallaxAndClamping();
    testHierarchicalFloorAndSuperchunkVersions();
    testFloorDivEdgeCases();
    testMinimapWindowCameraAndFloorSync();
    testMenuBarCameraAndFloorSsot();
    std::cout << "All MinimapTests passed.\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "[FAIL] " << e.what() << "\n";
    return 1;
  }
}
