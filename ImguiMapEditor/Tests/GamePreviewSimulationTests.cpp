#include "Core/OutfitColors.h"
#include "Domain/ChunkedMap.h"
#include "Domain/GamePreviewState.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "IO/ItemXmlReader.h"
#include "IO/Loader/SourceFragments.h"
#include "Rendering/Animation/CreatureAnimation.h"
#include "Services/ClientDataService.h"
#include "Services/GamePreview/PreviewPathfinder.h"
#include "Services/GamePreview/PreviewPlayerSimulator.h"
#include "Services/GamePreview/PreviewItemResolver.h"
#include "Services/GamePreview/TileTraversalRules.h"
#include "Services/ItemDefinitionResolver.h"
#include "Tests/TestEntry.h"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Services::GamePreview;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

std::unique_ptr<Domain::Item> makeItem(const Domain::ItemType &type,
                                       uint16_t override_id = 0) {
  auto item = std::make_unique<Domain::Item>(
      override_id ? override_id : static_cast<uint16_t>(type.server_id));
  item->setType(&type);
  return item;
}

void fillFlatGround(Domain::ChunkedMap &map, int x0, int y0, int x1, int y1, int16_t z, const Domain::ItemType &gt) {
  for (int y = y0; y <= y1; ++y)
    for (int x = x0; x <= x1; ++x)
      map.getOrCreateTile(x, y, z)->emplaceGround(static_cast<uint16_t>(gt.server_id), &gt);
}

void testItemXmlAndResolver() {
  const auto tmp_path =
      std::filesystem::temp_directory_path() / "tme_game_preview_items_test.xml";
  {
    std::ofstream out(tmp_path);
    out << R"(<?xml version="1.0" encoding="UTF-8"?>
<items>
  <item id="1001" name="south alt stair">
    <attribute key="floorchange" value="southalt"/>
  </item>
  <item id="1002" name="east alt stair">
    <attribute key="floorchange" value="eastalt"/>
  </item>
  <item id="1003" name="north alt stair">
    <attribute key="floorchange" value="northalt"/>
  </item>
  <item id="1004" name="west alt stair">
    <attribute key="floorchange" value="westalt"/>
  </item>
  <item id="1005" name="up stair">
    <attribute key="floorchange" value="up"/>
  </item>
  <item id="1006" name="blocker">
    <attribute key="blocking" value="1"/>
  </item>
  <item id="1007" name="walkstack item">
    <attribute key="walkstack" value="0"/>
  </item>
</items>
)";
  }

  const IO::ItemXmlResult res = IO::ItemXmlReader::load(tmp_path);
  std::filesystem::remove(tmp_path);
  require(res.success && res.items.size() == 7,
          "ItemXmlReader failed to load 7 test items: " + res.error);

  auto findFrag = [&](uint16_t id) -> const IO::XmlItemFragment & {
    for (const auto &f : res.items)
      if (f.server_id == id) return f;
    throw std::runtime_error("Missing XML fragment id=" + std::to_string(id));
  };

  Domain::ItemType t_south_ex, t_east_ex, t_north_ex, t_west_ex, t_up, t_block, t_ws;
  t_south_ex.server_id = 1001; t_east_ex.server_id = 1002;
  t_north_ex.server_id = 1003; t_west_ex.server_id = 1004;
  t_up.server_id = 1005; t_block.server_id = 1006;
  t_ws.server_id = 1007; t_ws.flags = Domain::ItemFlag::BlockPathfinder;

  Services::ItemDefinitionResolver::mergeXmlOverride(t_south_ex, findFrag(1001));
  Services::ItemDefinitionResolver::mergeXmlOverride(t_east_ex, findFrag(1002));
  Services::ItemDefinitionResolver::mergeXmlOverride(t_north_ex, findFrag(1003));
  Services::ItemDefinitionResolver::mergeXmlOverride(t_west_ex, findFrag(1004));
  Services::ItemDefinitionResolver::mergeXmlOverride(t_up, findFrag(1005));
  Services::ItemDefinitionResolver::mergeXmlOverride(t_block, findFrag(1006));
  Services::ItemDefinitionResolver::mergeXmlOverride(t_ws, findFrag(1007));

  require(t_south_ex.floor_change && t_south_ex.floor_change_south_ex, "southalt flag missing");
  require(t_east_ex.floor_change && t_east_ex.floor_change_east_ex, "eastalt flag missing");
  require(t_north_ex.floor_change && t_north_ex.floor_change_north_ex, "northalt flag missing");
  require(t_west_ex.floor_change && t_west_ex.floor_change_west_ex, "westalt flag missing");
  require(t_up.floor_change && t_up.hasFlag(Domain::ItemFlag::FloorChange), "up floor_change missing");
  require(t_block.isBlocking(), "blocking XML attribute should set Unpassable");
  require(t_ws.hasFlag(Domain::ItemFlag::BlockPathfinder), "walkStack=0 must not clear BlockPathfinder");

  // Bidirectional ItemFlag::FloorChange* <-> bool floor_change_* sync via normalize
  Domain::ItemType from_flags, from_bools;
  from_flags.server_id = 2001;
  from_flags.flags = Domain::ItemFlag::FloorChangeDown | Domain::ItemFlag::FloorChangeNorth;
  from_bools.server_id = 2002;
  from_bools.floor_change_east = from_bools.floor_change_south = from_bools.floor_change_west = true;
  std::vector<Domain::ItemType> items{from_flags, from_bools};
  Services::ItemDefinitionResolver::normalizeResolvedItemTypes(items);

  require(items[0].floor_change && items[0].floor_change_down && items[0].floor_change_north &&
              items[0].hasFlag(Domain::ItemFlag::FloorChange), "ItemFlag->bool floor_change sync failed");
  require(items[1].hasFlag(Domain::ItemFlag::FloorChangeEast) &&
              items[1].hasFlag(Domain::ItemFlag::FloorChangeSouth) &&
              items[1].hasFlag(Domain::ItemFlag::FloorChangeWest) &&
              items[1].hasFlag(Domain::ItemFlag::FloorChange), "bool->ItemFlag floor_change sync failed");
  std::cout << "[PASS] ItemXmlReader & ItemDefinitionResolver floorchange/blocking/walkStack\n";
}

void testOutfitColorsAndSpeedLawAndAnimation() {
  require(Rendering::OUTFIT_COLOR_COUNT == 133, "Expected exactly 133 outfit colors");
  require(Rendering::getOutfitColorRGB(40) == 0xBF9F5Fu, "Outfit color index 40 mismatch");
  for (size_t i = 0; i < Rendering::OUTFIT_COLOR_COUNT; ++i) {
    require(Rendering::getOutfitColorRGB(static_cast<uint8_t>(i)) <= 0xFFFFFFu, "Invalid RGB value");
  }
  require(Rendering::getOutfitColorRGB(200) == 0xFFFFFFu, "Out-of-range fallback must be white");

  // Step duration: Legacy (<981) vs GameNewSpeedLaw (>=981), >=860 50ms snap, >810 3x vs 2x diag
  const int64_t leg_760_card = PreviewPlayerSimulator::computeStepDurationMs(220, 150, 760, false);
  const int64_t leg_760_diag = PreviewPlayerSimulator::computeStepDurationMs(220, 150, 760, true);
  require(leg_760_card == static_cast<int64_t>((1000.0 * 150.0) / 220.0), "Legacy 760 duration mismatch");
  require(leg_760_diag == leg_760_card * 2, "Legacy <=810 diagonal multiplier must be 2x");

  const int64_t leg_860_card = PreviewPlayerSimulator::computeStepDurationMs(220, 150, 860, false);
  const int64_t leg_860_diag = PreviewPlayerSimulator::computeStepDurationMs(220, 150, 860, true);
  require(leg_860_card % 50 == 0 && leg_860_card == 700, "860+ duration should ceiling-snap to 50ms");
  require(leg_860_diag == leg_860_card * 3, "Client >810 diagonal multiplier must be 3x");

  const int64_t new_981_card = PreviewPlayerSimulator::computeStepDurationMs(220, 150, 981, false);
  const int64_t new_981_diag = PreviewPlayerSimulator::computeStepDurationMs(220, 150, 981, true);
  require(new_981_card != leg_860_card && new_981_card % 50 == 0, "981+ GameNewSpeedLaw mismatch");
  require(new_981_diag == new_981_card * 3, "981+ diagonal multiplier must be 3x");

  // CreatureAnimation::resolveWalkingFrame
  IO::DatItemFragment legacy; legacy.frames = 3;
  auto rf_idle = Rendering::CreatureAnimation::resolveWalkingFrame(legacy, false, false, 740, 500, 100, 200);
  auto rf_pause = Rendering::CreatureAnimation::resolveWalkingFrame(legacy, true, true, 860, 1500, 600, 200);
  auto rf_move = Rendering::CreatureAnimation::resolveWalkingFrame(legacy, true, false, 860, 500, 120, 200);
  require(!rf_idle.use_walking_group && rf_idle.frame == 0, "Legacy standing frame must be 0");
  require(rf_pause.frame == 0, "Legacy diagonal pause frame must be 0");
  require(rf_move.frame >= 1 && rf_move.frame <= 2, "Legacy moving frame must cycle 1..phases");

  IO::DatItemFragment enh1050; enh1050.frames = 9; enh1050.has_animation_data = true;
  auto rf_enh = Rendering::CreatureAnimation::resolveWalkingFrame(enh1050, true, false, 1050, 480, 160, 0);
  require(!rf_enh.use_walking_group && rf_enh.frame >= 1 && rf_enh.frame <= 8, "Enhanced 10.50 out of range");

  IO::DatItemFragment dual;
  dual.has_frame_groups = true; dual.idle_frames = 2; dual.has_animation_data = true;
  dual.frame_durations = {{200, 200}, {200, 200}}; dual.total_duration = 400;
  dual.walk_frames = 3; dual.walk_sprite_ids = {1, 2, 3};
  dual.walk_frame_durations = {{100, 100}, {100, 100}, {100, 100}}; dual.walk_total_duration = 300;
  auto rf_d_idle = Rendering::CreatureAnimation::resolveWalkingFrame(dual, false, false, 1098, 500, 50, 250);
  auto rf_d_walk = Rendering::CreatureAnimation::resolveWalkingFrame(dual, true, false, 1098, 500, 150, 0);
  auto rf_d_pause = Rendering::CreatureAnimation::resolveWalkingFrame(dual, true, true, 1098, 500, 150, 250);
  require(!rf_d_idle.use_walking_group && rf_d_idle.frame == 1, "Dual idle duration mismatch");
  require(rf_d_walk.use_walking_group && rf_d_walk.frame == 1, "Dual walk duration mismatch");
  require(!rf_d_pause.use_walking_group && rf_d_pause.frame == 1, "Dual diagonal pause must use idle");

  IO::DatItemFragment dual2;
  dual2.has_frame_groups = true; dual2.idle_frames = 1;
  dual2.walk_frames = 2; dual2.walk_sprite_ids = {1, 2};
  const int64_t step_220 = PreviewPlayerSimulator::computeStepDurationMs(220, 150, 1098, false);
  auto rf_d2_early = Rendering::CreatureAnimation::resolveWalkingFrame(dual2, true, false, 1098, step_220, 100, 0);
  auto rf_d2_next = Rendering::CreatureAnimation::resolveWalkingFrame(dual2, true, false, 1098, step_220, 250, 0);
  require(rf_d2_early.use_walking_group && rf_d2_early.frame == 0 &&
              rf_d2_next.use_walking_group && rf_d2_next.frame == 1,
          "2-frame dual-group outfit must cap foot delay at 205ms");
  const auto vp_min = Domain::sanitizeViewportConfig({3, 3});
  const auto vp_max = Domain::sanitizeViewportConfig({50, 50});
  require(vp_min.visible_width == 15 && vp_min.visible_height == 11 &&
              vp_max.visible_width == 33 && vp_max.visible_height == 33,
          "sanitizeViewportConfig bounds mismatch (15x11..33x33)");
  std::cout << "[PASS] OutfitColors, StepDuration speed laws, CreatureAnimation & Viewport bounds\n";
}

void testPathfinder() {
  Domain::ItemType ground, wall, block_pf;
  ground.server_id = 100; ground.group = Domain::ItemGroup::Ground;
  wall.server_id = 200; wall.flags = Domain::ItemFlag::Unpassable;
  block_pf.server_id = 201; block_pf.flags = Domain::ItemFlag::BlockPathfinder;

  Domain::ChunkedMap map;
  fillFlatGround(map, 0, 0, 150, 10, 7, ground);
  Domain::PreviewTileOverrides opened;

  // Unwalkable wall forces detour
  map.getOrCreateTile(5, 5, 7)->addItem(makeItem(wall));
  auto path_detour = findPath(map, {4, 5, 7}, {6, 5, 7}, nullptr, opened, false);
  require(path_detour.size() >= 2, "Pathfinder should route around wall");
  for (int x = 4, y = 5, i = 0; i < static_cast<int>(path_detour.size()); ++i) {
    int dx = 0, dy = 0;
    directionDelta(path_detour[i], dx, dy);
    x += dx; y += dy;
    require(!(x == 5 && y == 5), "Path stepped through unwalkable wall");
  }

  // Intermediate BlockPathfinder blocked, goalPos BlockPathfinder allowed
  map.getOrCreateTile(10, 5, 7)->addItem(makeItem(block_pf));
  auto path_goal_pf =
      findPath(map, {9, 5, 7}, {10, 5, 7}, nullptr, opened, false);
  require(path_goal_pf.size() == 1 && path_goal_pf[0] == DIR_EAST,
          "Goal tile with BlockPathfinder must remain pathable");
  auto path_around_pf =
      findPath(map, {9, 5, 7}, {11, 5, 7}, nullptr, opened, false);
  require(path_around_pf.size() >= 2, "Path should detour around intermediate BlockPathfinder");
  require(path_around_pf[0] != DIR_EAST, "Intermediate BlockPathfinder must block step");

  // 3x diagonal cost prefers 2 cardinal steps (cost 2) over 1 diagonal (cost 3)
  auto path_diag = findPath(map, {20, 2, 7}, {21, 3, 7}, nullptr, opened, false);
  require(path_diag.size() == 2,
          "3x diagonal cost should prefer 2 cardinal steps over 1 diagonal");

  // No ground blocks normal path, no_clip goes straight across void and walls
  auto path_void_blocked =
      findPath(map, {5, 5, 7}, {5, 20, 7}, nullptr, opened, false);
  require(path_void_blocked.empty(), "Normal path must not cross void");
  auto path_noclip =
      findPath(map, {5, 5, 7}, {5, 20, 7}, nullptr, opened, true);
  require(path_noclip.size() == 15, "no_clip path should cross void/walls directly");

  // 127-step cap
  auto path_long = findPath(map, {0, 0, 7}, {140, 0, 7}, nullptr, opened, false);
  require(path_long.size() == 127,
          "Pathfinder must cap paths at 127 steps, got " +
              std::to_string(path_long.size()));

  // max_dist_from_goal = 1
  auto path_adj =
      findPath(map, {0, 1, 7}, {5, 1, 7}, nullptr, opened, false, 1);
  require(path_adj.size() == 4, "max_dist_from_goal=1 should stop adjacent");

  // projectClickToPlayerFloor: floor 5 (z_shift=+2 relative to floor 7) projects -2
  const Domain::Position proj = projectClickToPlayerFloor({10, 10, 5}, 7);
  require(proj == Domain::Position(8, 8, 7),
          "projectClickToPlayerFloor mismatch");
  std::cout << "[PASS] PreviewPathfinder (walls, BlockPathfinder, 3x diag, 127 cap, no_clip)\n";
}

void testTraversalAndRmbAndSimulator() {
  Domain::ItemType ground, parcel, stair_down, stair_south_ex, stair_east_ex,
      stair_up, door, shovel_hole, ladder, grate, rope_id, rope_desc, wall;
  ground.server_id = 100; ground.group = Domain::ItemGroup::Ground;
  parcel.server_id = 110; parcel.elevation = 10; parcel.flags = Domain::ItemFlag::HasElevation;
  stair_down.server_id = 120; stair_down.floor_change = true; stair_down.floor_change_down = true;
  stair_south_ex.server_id = 121; stair_south_ex.floor_change = true; stair_south_ex.floor_change_south_ex = true;
  stair_east_ex.server_id = 122; stair_east_ex.floor_change = true; stair_east_ex.floor_change_east_ex = true;
  stair_up.server_id = 123; stair_up.floor_change = true; stair_up.floor_change_north = true;
  door.server_id = 130; door.group = Domain::ItemGroup::Door;
  door.item_type = Domain::ItemTypeEnum::Door; door.flags = Domain::ItemFlag::Unpassable;
  shovel_hole.server_id = 468; shovel_hole.name = "loose stone pile"; shovel_hole.group = Domain::ItemGroup::Ground;
  ladder.server_id = 1386; ladder.name = "ladder";
  grate.server_id = 430; grate.name = "sewer grate"; grate.group = Domain::ItemGroup::Ground;
  rope_id.server_id = 384; rope_id.name = "dirt floor"; rope_id.description = "There is a hole in the ceiling."; rope_id.group = Domain::ItemGroup::Ground;
  rope_desc.server_id = 900; rope_desc.description = "There is a hole in the ceiling.";
  wall.server_id = 200; wall.flags = Domain::ItemFlag::Unpassable;

  Domain::ItemType shovel_hole_open;
  shovel_hole_open.server_id = 469; shovel_hole_open.name = "hole";
  shovel_hole_open.group = Domain::ItemGroup::Ground;
  shovel_hole_open.floor_change = true; shovel_hole_open.floor_change_down = true;
  shovel_hole_open.decayTo = 468; shovel_hole_open.decay_target_known = true;

  Services::ClientDataService nav_cd;
  nav_cd.getItemTypes() = {ground, shovel_hole, shovel_hole_open, ladder, grate, rope_id};
  nav_cd.rebuildItemIndexes();
  Domain::PreviewInteractionConfig nav_cfg;
  nav_cfg.server_ids.up_ladders = {1386};
  nav_cfg.server_ids.down_uses = {430};
  nav_cfg.server_ids.rope_spots = {384, 900};
  nav_cd.setPreviewInteractionConfig(std::move(nav_cfg));

  Domain::ChunkedMap map;
  Domain::PreviewTileOverrides opened;
  fillFlatGround(map, 0, 0, 40, 20, 6, ground);
  fillFlatGround(map, 0, 0, 40, 20, 7, ground);
  fillFlatGround(map, 0, 0, 40, 20, 8, ground);
  fillFlatGround(map, 0, 0, 40, 20, 9, ground);

  // 24px draw elevation cap
  auto *elev_tile = map.getOrCreateTile(2, 2, 7);
  elev_tile->addItem(makeItem(parcel));
  elev_tile->addItem(makeItem(parcel));
  elev_tile->addItem(makeItem(parcel));
  require(getTileDrawElevation(elev_tile, nullptr) == 24,
          "Tile draw elevation must cap at 24px");

  // 3-parcel climb UP on floor 6 -> 5 (allowed) vs 8 -> 7 (forbidden)
  fillFlatGround(map, 5, 5, 7, 7, 5, ground);
  auto *p6 = map.getOrCreateTile(5, 5, 6);
  p6->addItem(makeItem(parcel)); p6->addItem(makeItem(parcel)); p6->addItem(makeItem(parcel));
  map.getOrCreateTile(6, 5, 6)->addItem(makeItem(wall));
  auto climb_ok = resolveElevationClimb(map, {5, 5, 6}, {6, 5, 6}, nullptr, opened);
  require(climb_ok.triggered && climb_ok.dest == Domain::Position(6, 5, 5),
          "3-parcel climb up 6->5 failed");
  auto climb_diag = resolveElevationClimb(map, {5, 5, 6}, {6, 6, 6}, nullptr, opened);
  require(!climb_diag.triggered, "3-parcel climb must be cardinal-only");
  auto *p8 = map.getOrCreateTile(5, 5, 8);
  p8->addItem(makeItem(parcel)); p8->addItem(makeItem(parcel)); p8->addItem(makeItem(parcel));
  map.getOrCreateTile(6, 5, 8)->addItem(makeItem(wall));
  require(!resolveElevationClimb(map, {5, 5, 8}, {6, 5, 8}, nullptr, opened).triggered,
          "3-parcel climb up 8->7 must be forbidden");
  // 3-parcel climb DOWN 7 -> 8 (forbidden) vs 8 -> 9 (allowed)
  map.removeTile(10, 5, 7);
  map.getOrCreateTile(10, 5, 8)->addItem(makeItem(parcel));
  map.getOrCreateTile(10, 5, 8)->addItem(makeItem(parcel));
  map.getOrCreateTile(10, 5, 8)->addItem(makeItem(parcel));
  require(!resolveElevationClimb(map, {9, 5, 7}, {10, 5, 7}, nullptr, opened).triggered,
          "3-parcel climb down 7->8 must be forbidden");
  map.removeTile(10, 5, 8);
  auto *p9 = map.getOrCreateTile(10, 5, 9);
  p9->addItem(makeItem(parcel)); p9->addItem(makeItem(parcel)); p9->addItem(makeItem(parcel));
  require(resolveElevationClimb(map, {9, 5, 8}, {10, 5, 8}, nullptr, opened).triggered,
          "3-parcel climb down 8->9 should succeed");

  // Teleport + cycle protection
  auto tp_a = std::make_unique<Domain::Item>(500);
  tp_a->setTeleportDestination(Domain::Position(15, 5, 7));
  map.getOrCreateTile(14, 5, 7)->addItem(std::move(tp_a));
  auto tp_b = std::make_unique<Domain::Item>(500);
  tp_b->setTeleportDestination(Domain::Position(14, 5, 7));
  map.getOrCreateTile(15, 5, 7)->addItem(std::move(tp_b));
  auto tp_res = resolveTeleportDestination(map, {14, 5, 7});
  require(tp_res.triggered && tp_res.dest == Domain::Position(15, 5, 7),
          "Teleport cycle protection failed");

  // FloorChange: down + southalt/eastalt bounce avoidance + chain cap 16
  map.getOrCreateTile(20, 10, 7)->addItem(makeItem(stair_down));
  map.getOrCreateTile(20, 9, 8)->addItem(makeItem(stair_south_ex));
  auto fc_s = resolveFloorChangeDestination(map, {20, 10, 7}, nullptr, opened);
  require(fc_s.triggered && fc_s.dest == Domain::Position(20, 8, 8),
          "down + southalt bounce avoidance failed");
  map.getOrCreateTile(24, 10, 7)->addItem(makeItem(stair_down));
  map.getOrCreateTile(23, 10, 8)->addItem(makeItem(stair_east_ex));
  auto fc_e = resolveFloorChangeDestination(map, {24, 10, 7}, nullptr, opened);
  require(fc_e.triggered && fc_e.dest == Domain::Position(22, 10, 8),
          "down + eastalt bounce avoidance failed");
  // Floor chain cap 16 across floors 0..15 (up->down ping-pong or vertical stack)
  for (int16_t z = 0; z < 15; ++z) {
    map.getOrCreateTile(30, 10, z)->emplaceGround(100, &ground);
    map.getOrCreateTile(30, 10, z)->addItem(makeItem(stair_down));
  }
  map.getOrCreateTile(30, 10, 15)->emplaceGround(100, &ground);
  auto fc_chain = resolveFloorChangeDestination(map, {30, 10, 0}, nullptr, opened);
  require(fc_chain.triggered && fc_chain.dest.z == 15,
          "Vertical floorChange chain should reach floor 15 cleanly");

  // moveUpstairs order: South first, then North
  require(moveUpstairs(map, {10, 10, 8}, nullptr, opened) ==
              Domain::Position(10, 11, 7),
          "moveUpstairs must prefer South first");
  map.getOrCreateTile(10, 11, 7)->addItem(makeItem(wall));
  require(moveUpstairs(map, {10, 10, 8}, nullptr, opened) ==
              Domain::Position(10, 9, 7),
          "moveUpstairs must choose North when South is blocked");

  // RMB: ladder (ID-driven), sewer grate (ID-driven), rope (ID + structural floor_change_down)
  map.getOrCreateTile(2, 10, 8)->addItem(makeItem(ladder));
  require(resolveRmbAction(map, {2, 10, 8}, &nav_cd, opened).type ==
              RmbActionType::Teleport,
          "RMB ladder should teleport up");
  map.getOrCreateTile(3, 10, 7)->emplaceGround(430, &grate);
  auto rmb_grate = resolveRmbAction(map, {3, 10, 7}, &nav_cd, opened);
  require(rmb_grate.type == RmbActionType::Teleport &&
              rmb_grate.dest == Domain::Position(3, 10, 8),
          "RMB sewer grate should descend");
  map.getOrCreateTile(4, 10, 8)->emplaceGround(384, &rope_id);
  require(resolveRmbAction(map, {4, 10, 8}, &nav_cd, opened).type ==
              RmbActionType::Teleport,
          "RMB rope spot should ascend");
  map.getOrCreateTile(5, 10, 8)->addItem(makeItem(rope_desc));
  require(resolveRmbAction(map, {5, 10, 8}, &nav_cd, opened).type ==
              RmbActionType::Teleport,
          "RMB rope ID should ascend");
  map.getOrCreateTile(6, 10, 7)->addItem(makeItem(stair_down));
  require(resolveRmbAction(map, {6, 10, 8}, nullptr, opened).type ==
              RmbActionType::Teleport,
          "RMB structural floor_change_down at z-1 should ascend");

  // Preview-only RMB door & shovel hole — ChunkedMap stays 100% unmutated!
  auto *door_tile = map.getOrCreateTile(2, 14, 7); door_tile->addItem(makeItem(door));
  auto *hole_tile = map.getOrCreateTile(3, 14, 7); hole_tile->emplaceGround(468, nav_cd.getItemTypeByServerId(468));
  const uint32_t ver_before = map.getChunk(0, 0, 7)->getContentVersion();
  Domain::GamePreviewState state; state.player.pos = {1, 14, 7}; state.player.spawned = true;
  require(PreviewPlayerSimulator::requestRmbInteract(state, {2, 14, 7}, map, nullptr, 860), "RMB toggle door failed");
  require(isTileWalkable(map, {2, 14, 7}, nullptr, state.player.preview_overrides), "Opened door walkable");
  require(PreviewPlayerSimulator::requestRmbInteract(state, {3, 14, 7}, map, &nav_cd, 860), "RMB toggle hole failed");
  for (int i = 0; i < 40 && (state.player.walking || state.player.has_pending_rmb); ++i)
    PreviewPlayerSimulator::update(state, map, &nav_cd, 860, 200);
  require(!state.player.walking && !state.player.has_pending_rmb, "Auto-walk RMB hole interaction did not complete");
  require(hasFloorChangeDown(hole_tile, &nav_cd, state.player.preview_overrides), "Opened hole floor_change_down");
  require(map.getChunk(0, 0, 7)->getContentVersion() == ver_before && door_tile->getItems().front()->getServerId() == 130 &&
              hole_tile->getGround()->getServerId() == 468, "RMB preview actions mutated ChunkedMap!");

  // Simulator: diagonal walkOffset uses cardinal duration; auto-walk RMB; no_clip
  state.player.pos = {1, 14, 7};
  state.player.no_clip = false;
  require(PreviewPlayerSimulator::requestStep(state, DIR_NORTHEAST, map, nullptr, 860),
          "Diagonal step failed");
  require(state.player.step_duration_ms == state.player.cardinal_duration_ms * 3,
          "Diagonal step_duration_ms must be 3x cardinal_duration_ms");
  PreviewPlayerSimulator::update(
      state, map, nullptr, 860, state.player.cardinal_duration_ms);
  require(std::fabs(state.player.walk_offset_x) < 0.01f &&
              std::fabs(state.player.walk_offset_y) < 0.01f &&
              state.player.walking,
          "Diagonal walkOffset should reach 0 at cardinal_duration_ms while paused");
  PreviewPlayerSimulator::update(
      state, map, nullptr, 860, state.player.step_duration_ms);

  // Auto-walk RMB to closed door 4 tiles away -> opens on arrival within dist <= 1
  state.player.preview_overrides.clear(); state.player.pos = {6, 14, 7};
  require(PreviewPlayerSimulator::requestRmbInteract(state, {2, 14, 7}, map, nullptr, 860), "requestRmbInteract auto-walk failed");
  for (int i = 0; i < 40 && !state.player.preview_overrides.hasAnyAt(packTilePos({2, 14, 7})); ++i)
    PreviewPlayerSimulator::update(state, map, nullptr, 860, 200);
  require(state.player.preview_overrides.hasAnyAt(packTilePos({2, 14, 7})), "requestRmbInteract did not execute door toggle");

  // no_clip bypasses collisions/triggers and clamps changeFloorNoClip to [0..15]
  state.player.no_clip = true; state.player.pos = {20, 10, 7};
  require(PreviewPlayerSimulator::requestStep(state, DIR_EAST, map, nullptr, 860), "no_clip step failed");
  PreviewPlayerSimulator::changeFloorNoClip(state, -100);
  require(state.player.pos.z == 0, "changeFloorNoClip must clamp to 0");
  PreviewPlayerSimulator::changeFloorNoClip(state, 100);
  require(state.player.pos.z == 15, "changeFloorNoClip must clamp to 15");

  // Direct elevation snap (no smooth interpolation mid-step)
  map.getOrCreateTile(5, 13, 7)->addItem(makeItem(parcel));
  Domain::GamePreviewState smooth_state;
  smooth_state.player.pos = {5, 14, 7}; smooth_state.player.spawned = true; smooth_state.player.speed = 220;
  require(PreviewPlayerSimulator::requestStep(smooth_state, DIR_NORTH, map, nullptr, 860), "Smooth step north failed");
  require(std::fabs(smooth_state.player.current_elevation - 10.0f) < 0.01f,
          "Elevation must snap immediately to target tile elevation");
  const int64_t card_ms = smooth_state.player.cardinal_duration_ms;
  PreviewPlayerSimulator::update(smooth_state, map, nullptr, 860, card_ms / 3, DIR_NORTH);
  require(std::fabs(smooth_state.player.current_elevation - 10.0f) < 0.01f,
          "Elevation must remain snapped mid-step");
  const float expected_rem = 32.0f * (1.0f - static_cast<float>(card_ms / 3) / static_cast<float>(card_ms));
  require(std::fabs(smooth_state.player.walk_offset_y - expected_rem) < 0.05f &&
              std::fabs(smooth_state.player.walk_offset_y - std::round(smooth_state.player.walk_offset_y)) > 0.01f,
          "walk_offset_y must interpolate smoothly as float");
  const int64_t overflow = 37;
  PreviewPlayerSimulator::update(smooth_state, map, nullptr, 860, (card_ms - card_ms / 3) + overflow, DIR_NORTH);
  require(smooth_state.player.pos == Domain::Position(5, 12, 7) && smooth_state.player.walking &&
              smooth_state.player.walk_elapsed_ms == overflow, "overflow_ms must chain into next held_dir step");
  require(smooth_state.player.walk_anim_ms == card_ms + overflow, "walk_anim_ms must stay continuous");
  PreviewPlayerSimulator::update(smooth_state, map, nullptr, 860, card_ms + 100, -1);
  require(!smooth_state.player.walking && smooth_state.player.walk_anim_ms == 0 &&
              smooth_state.player.last_cardinal_duration_ms == 0, "walk_anim_ms must reset after idle_grace_ms");

  Services::ClientDataService cd;
  Domain::ItemType d_closed, d_open, d_fb_closed, d_fb_open;
  d_closed.server_id = 1209; d_closed.group = Domain::ItemGroup::Door; d_closed.item_type = Domain::ItemTypeEnum::Door; d_closed.flags = Domain::ItemFlag::Unpassable;
  d_open.server_id = 1220; d_open.group = Domain::ItemGroup::Door; d_open.item_type = Domain::ItemTypeEnum::Door;
  d_fb_closed.server_id = 1300; d_fb_closed.group = Domain::ItemGroup::Door; d_fb_closed.item_type = Domain::ItemTypeEnum::Door; d_fb_closed.flags = Domain::ItemFlag::Unpassable;
  d_fb_open.server_id = 1302; d_fb_open.group = Domain::ItemGroup::Door; d_fb_open.item_type = Domain::ItemTypeEnum::Door;
  cd.getItemTypes() = {d_closed, d_open, d_fb_closed, d_fb_open};
  cd.rebuildItemIndexes();
  cd.registerDoorTogglePair(1209, 1220);
  require(cd.resolveToggledDoorId(1209) == 1220 && cd.resolveToggledDoorId(1220) == 1209, "Door map lookup");
  require(cd.resolveToggledDoorId(1300) == 1302 && cd.resolveToggledDoorId(1302) == 1300, "Door +-1/+-2 fallback");

  // Open door toggled via RMB becomes unwalkable again when closed, with zero map mutation
  auto *od_tile = map.getOrCreateTile(12, 14, 7);
  auto od_item = std::make_unique<Domain::Item>(1220);
  od_item->setType(cd.getItemTypeByServerId(1220));
  od_tile->addItem(std::move(od_item));
  const uint32_t od_ver = map.getChunk(0, 0, 7)->getContentVersion();
  Domain::GamePreviewState door_state;
  door_state.player.pos = {11, 14, 7}; door_state.player.spawned = true;
  require(isTileWalkable(map, {12, 14, 7}, &cd, door_state.player.preview_overrides), "Open door walkable");
  require(PreviewPlayerSimulator::requestRmbInteract(door_state, {12, 14, 7}, map, &cd, 860), "RMB toggle door closed");
  require(!isTileWalkable(map, {12, 14, 7}, &cd, door_state.player.preview_overrides), "Closed door blocks walk");
  require(map.getChunk(0, 0, 7)->getContentVersion() == od_ver && od_tile->getItems().front()->getServerId() == 1220, "Map mutated!");

  // Symmetric opened-hole walkability (ground & stacked) + unpaired door fallback with client_data != nullptr
  Domain::ItemType hole_g_closed, hole_g_open, hole_s_closed, hole_s_open, unpaired_door;
  hole_g_closed.server_id = 468; hole_g_closed.name = "loose stone pile"; hole_g_closed.group = Domain::ItemGroup::Ground; hole_g_closed.flags = Domain::ItemFlag::Unpassable;
  hole_g_open.server_id = 469; hole_g_open.name = "hole"; hole_g_open.group = Domain::ItemGroup::Ground; hole_g_open.floor_change_down = true; hole_g_open.decayTo = 468; hole_g_open.decay_target_known = true;
  hole_s_closed.server_id = 293; hole_s_closed.name = "grass"; hole_s_closed.flags = Domain::ItemFlag::Unpassable;
  hole_s_open.server_id = 294; hole_s_open.name = "pitfall"; hole_s_open.floor_change_down = true; hole_s_open.decayTo = 293; hole_s_open.decay_target_known = true;
  unpaired_door.server_id = 9100; unpaired_door.group = Domain::ItemGroup::Door; unpaired_door.item_type = Domain::ItemTypeEnum::Door;
  unpaired_door.flags = Domain::ItemFlag::Unpassable | Domain::ItemFlag::BlockMissiles;
  cd.getItemTypes().push_back(hole_g_closed);
  cd.getItemTypes().push_back(hole_g_open);
  cd.getItemTypes().push_back(hole_s_closed);
  cd.getItemTypes().push_back(hole_s_open);
  cd.getItemTypes().push_back(unpaired_door);
  cd.rebuildItemIndexes();
  require(cd.getPreviewInteractions().resolveOpenedHole(468) == 469 &&
              cd.getPreviewInteractions().resolveOpenedHole(293) == 294 &&
              cd.getPreviewInteractions().resolveOpenedHole(9999) == 0,
          "Data-driven resolveOpenedHole mismatch");

  Domain::PreviewTileOverrides preview_opened;
  map.getOrCreateTile(13, 14, 7)->emplaceGround(468, cd.getItemTypeByServerId(468));
  require(!isTileWalkable(map, {13, 14, 7}, &cd, preview_opened), "Closed unpassable ground hole must block walk");
  preview_opened.toggleItem(packTilePos({13, 14, 7}), 468, 469);
  require(isTileWalkable(map, {13, 14, 7}, &cd, preview_opened), "Opened ground hole must resolve to walkable open type");

  auto *stacked_hole_tile = map.getOrCreateTile(14, 14, 7);
  stacked_hole_tile->emplaceGround(100, &ground);
  auto sh_item = std::make_unique<Domain::Item>(293);
  sh_item->setType(cd.getItemTypeByServerId(293));
  stacked_hole_tile->addItem(std::move(sh_item));
  require(!isTileWalkable(map, {14, 14, 7}, &cd, preview_opened), "Closed unpassable stacked hole must block walk");
  preview_opened.toggleItem(packTilePos({14, 14, 7}), 293, 294);
  require(isTileWalkable(map, {14, 14, 7}, &cd, preview_opened), "Opened stacked hole must resolve to walkable open type");

  auto *unpaired_tile = map.getOrCreateTile(15, 14, 7);
  unpaired_tile->emplaceGround(100, &ground);
  auto ud_item = std::make_unique<Domain::Item>(9100);
  ud_item->setType(cd.getItemTypeByServerId(9100));
  const Domain::Item *ud_ptr = ud_item.get();
  unpaired_tile->addItem(std::move(ud_item));
  require(!isTileWalkable(map, {15, 14, 7}, &cd, preview_opened), "Closed unpaired door must block walk");
  preview_opened.toggleItem(packTilePos({15, 14, 7}), 9100, 0,
                            Domain::PreviewOverrideKind::InvertDoorFlags);
  require(isTileWalkable(map, {15, 14, 7}, &cd, preview_opened), "Opened unpaired door must invert unpassable fallback");
  const auto *ud_list = preview_opened.findTile(packTilePos({15, 14, 7}));
  const auto *ud_eff = resolvePreviewItemType(ud_ptr, ud_list, &cd);
  require(!effectiveItemBlocksProjectile(ud_ptr, ud_eff, ud_list) &&
              !effectiveItemIsUnpassable(ud_ptr, ud_eff, ud_list),
          "Unpaired opened door must invert both BlockMissiles and Unpassable");
  require(cd.getPreviewInteractions().isOpenableHole(468) &&
              cd.getPreviewInteractions().isOpenableHole(293) &&
              !cd.getPreviewInteractions().isOpenableHole(999999),
          "PreviewInteractionCatalog::isOpenableHole must enforce uint16 bounds");
  std::cout << "[PASS] TileTraversalRules, RMB actions, zero mutation & PreviewPlayerSimulator\n";
}

} // namespace

TME_TEST_MAIN(GamePreviewSimulationTests) {
  try {
    testItemXmlAndResolver();
    testOutfitColorsAndSpeedLawAndAnimation();
    testPathfinder();
    testTraversalAndRmbAndSimulator();
    std::cout << "All GamePreviewSimulationTests passed.\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "[FAIL] " << e.what() << "\n";
    return 1;
  }
}
