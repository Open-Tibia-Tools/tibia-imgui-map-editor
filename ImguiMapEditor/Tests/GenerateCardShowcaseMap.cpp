#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "IO/Compression/GzipCodec.h"
#include "IO/ItemXmlReader.h"
#include "IO/Otbm/OtbmReader.h"
#include "Services/ClientDataService.h"
#include "Services/ClientProtobufLoader.h"
#include "Services/ItemDefinitionResolver.h"
#include "Services/Map/MapSavingService.h"
#include "Utils/PathUtf8.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::IO;
using namespace MapEditor::Services;

namespace {

struct CliOptions {
  fs::path output_path;
  fs::path data_dir;
  fs::path client_path;
  bool gzip = false;
};

[[nodiscard]] bool isInsideDirectory(const fs::path &candidate,
                                     const fs::path &dir) {
  std::error_code ec1, ec2;
  const fs::path c = fs::weakly_canonical(candidate, ec1);
  const fs::path d = fs::weakly_canonical(dir, ec2);
  if (ec1 || ec2) {
    return false;
  }
  auto it_c = c.begin();
  auto it_d = d.begin();
  for (; it_d != d.end(); ++it_d, ++it_c) {
    if (it_c == c.end() || *it_c != *it_d) {
      return false;
    }
  }
  return true;
}

CliOptions parseArgs(int argc, char *argv[]) {
  CliOptions opts;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];
    auto nextVal = [&](const char *flag) -> fs::path {
      if (i + 1 >= argc) {
        throw std::runtime_error(std::string("Missing value for ") + flag);
      }
      return Utils::toUtf8Path(argv[++i]);
    };
    if (arg == "--output") {
      opts.output_path = nextVal("--output");
    } else if (arg == "--data-dir") {
      opts.data_dir = nextVal("--data-dir");
    } else if (arg == "--client-path") {
      opts.client_path = nextVal("--client-path");
    } else if (arg == "--gzip") {
      opts.gzip = true;
    } else {
      throw std::runtime_error("Unknown argument: " + std::string(arg));
    }
  }
  if (opts.output_path.empty()) {
    throw std::runtime_error(
        "Usage: GenerateCardShowcaseMap --output <path.otbm> --data-dir <data/1525-CrystalServer> [--client-path <tibia-15.25>] [--gzip]");
  }
  if (opts.data_dir.empty()) {
    opts.data_dir = fs::path("data") / "1525-CrystalServer";
  }
  if (isInsideDirectory(opts.output_path, fs::path("data"))) {
    throw std::runtime_error(
        "Refusing to write showcase map inside checked-in data/ directory");
  }
  return opts;
}

void requireCatalogLoaded(const CliOptions &opts, ClientDataService &cd) {
  std::vector<ItemType> items;
  if (!opts.client_path.empty()) {
    ClientVersion cv(1, 1525, "Tibia 15.25", 0);
    cv.setDataSource(ItemDataSource::Protobuf);
    cv.setClientPath(opts.client_path);
    auto loaded = ClientProtobufLoader::load(opts.client_path, cv);
    if (!loaded.success) {
      throw std::runtime_error("ClientProtobufLoader failed: " + loaded.error);
    }
    items = ItemDefinitionResolver::resolve(ItemDataSource::Protobuf, {},
                                            loaded.dat_result);
  }

  const auto xml_paths = ItemXmlReader::collectCandidatePaths(opts.data_dir);
  if (xml_paths.empty()) {
    throw std::runtime_error("No items.xml found under data dir: " +
                             Utils::fromUtf8Path(opts.data_dir));
  }

  std::unordered_map<uint32_t, size_t> index_by_id;
  index_by_id.reserve(items.size());
  for (size_t i = 0; i < items.size(); ++i) {
    index_by_id[items[i].server_id] = i;
  }

  for (const fs::path &xml_path : xml_paths) {
    const auto xml_res = ItemXmlReader::load(xml_path);
    if (!xml_res.success) {
      throw std::runtime_error("ItemXmlReader failed for " +
                               Utils::fromUtf8Path(xml_path) + ": " +
                               xml_res.error);
    }
    for (const auto &frag : xml_res.items) {
      auto it = index_by_id.find(frag.server_id);
      if (it == index_by_id.end()) {
        ItemType row;
        row.server_id = frag.server_id;
        row.client_id = frag.server_id;
        ItemDefinitionResolver::mergeXmlOverride(row, frag);
        index_by_id[row.server_id] = items.size();
        items.push_back(std::move(row));
      } else {
        ItemDefinitionResolver::mergeXmlOverride(items[it->second], frag);
      }
    }
  }

  ItemDefinitionResolver::normalizeResolvedItemTypes(items);
  cd.setItems(std::move(items));
}

Tile *ensureGroundTile(ChunkedMap &map, const ClientDataService &cd,
                       const Position &pos, uint32_t ground_id) {
  auto *tile = map.getOrCreateTile(pos);
  auto g = std::make_unique<Item>(ground_id);
  g->setType(cd.getItemTypeByServerId(ground_id));
  tile->setGround(std::move(g));
  return tile;
}

Item *addItem(Tile *tile, const ClientDataService &cd, uint32_t server_id,
              uint16_t count = 1u) {
  auto item = std::make_unique<Item>(server_id, count);
  item->setType(cd.getItemTypeByServerId(server_id));
  Item *raw = item.get();
  tile->addItem(std::move(item));
  return raw;
}

void fillRectGround(ChunkedMap &map, const ClientDataService &cd,
                    int32_t x0, int32_t y0, int32_t x1, int32_t y1, int16_t z,
                    uint32_t ground_id) {
  for (int32_t y = y0; y <= y1; ++y) {
    for (int32_t x = x0; x <= x1; ++x) {
      ensureGroundTile(map, cd, Position{x, y, z}, ground_id);
    }
  }
}

void buildGalleryMap(ChunkedMap &map, const ClientDataService &cd, bool gzip) {
  map.createNew(256, 256, 1525, toRawOtbmVersion(OtbmVersion::V5), 0, 0,
                "Map Card Showcase Gallery (15.25)");
  map.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Canary,
      .source = FormatDetectionSource::ExplicitUser,
      .container_format = MapContainerFormat::Otbm,
      .otbm_version = OtbmVersion::V5,
      .compress_gzip = gzip,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .spawn_codec_id = std::string(SpawnCodecs::kCanarySplit),
      .zone_system_id = std::string(ZoneSystems::kCanary),
      .fluid_mapping = FluidMapping::Tfs,
  });
  map.setZoneStore(std::make_unique<CanaryZoneStore>());

  // Neat grass base across gallery campus
  fillRectGround(map, cd, 96, 96, 148, 144, 7, 106u);

  // Station 1: Town Temple (100, 100, 7)
  fillRectGround(map, cd, 98, 98, 102, 102, 7, 409u);
  addItem(map.getTile({98, 98, 7}), cd, 2153u);
  addItem(map.getTile({102, 98, 7}), cd, 2153u);
  addItem(map.getTile({98, 102, 7}), cd, 2153u);
  addItem(map.getTile({102, 102, 7}), cd, 2153u);
  map.addTown(1, "Showcase City", Position{100, 100, 7});
  auto *welcome_statue = addItem(map.getTile({100, 99, 7}), cd, 2027u);
  welcome_statue->setText("Welcome to the 15.25 Map Card Showcase Gallery!");

  // Station 2: Ground Attrs (108, 100, 7)
  auto *t_gattr = ensureGroundTile(map, cd, Position{108, 100, 7}, 410u);
  t_gattr->getGround()->setActionId(1001);
  t_gattr->getGround()->setUniqueId(2001);

  // Station 3: Item + AID/UID (116, 100, 7) — no synthetic description
  auto *t_desc = ensureGroundTile(map, cd, Position{116, 100, 7}, 416u);
  auto *desc_statue = addItem(t_desc, cd, 2027u);
  desc_statue->setActionId(1100);
  desc_statue->setUniqueId(2100);

  // Station 4: 15-line CRLF Book Text Well (124, 100, 7)
  auto *t_book = ensureGroundTile(map, cd, Position{124, 100, 7}, 408u);
  auto *book = addItem(t_book, cd, 2821u);
  book->setText(
      "Chapter I - Modular Map Cards\r\n"
      "Line 2: Gold sunken text well\r\n"
      "Line 3: CRLF normalized to LF\r\n"
      "Line 4: Verdana Small typography\r\n"
      "Line 5: ASCII-safe formatting\r\n"
      "Line 6: Semantic accent colors\r\n"
      "Line 7: Zero duplicate painters\r\n"
      "Line 8: Cache invalidation epochs\r\n"
      "Line 9: Stack-aware clamping\r\n"
      "Line 10: Dark & Light WCAG AA\r\n"
      "Line 11: Multi-floor isolation\r\n"
      "Line 12 (visible cap boundary)\r\n"
      "Line 13 (should trigger [...])\r\n"
      "Line 14\r\n"
      "Line 15");

  // Station 5: Sign & Blackboard (132, 100, 7) & (133, 100, 7)
  auto *t_sign = ensureGroundTile(map, cd, Position{132, 100, 7}, 416u);
  addItem(t_sign, cd, 2012u)->setText("Gallery East Wing -> Doors & Teleports");
  auto *t_bb = ensureGroundTile(map, cd, Position{133, 100, 7}, 416u);
  addItem(t_bb, cd, 2598u)->setText("Blackboard Note:\r\nToggle Y to hide item cards.");

  // Station 6: Stone Wall Corridor + Closed/Open Doors (140..142, 100, 7)
  fillRectGround(map, cd, 139, 99, 143, 101, 7, 416u);
  addItem(map.getTile({139, 100, 7}), cd, 5647u);
  auto *d_closed = addItem(map.getTile({140, 100, 7}), cd, 1628u);
  d_closed->setDoorId(1);
  d_closed->setActionId(1201);
  addItem(map.getTile({141, 100, 7}), cd, 5647u);
  auto *d_open = addItem(map.getTile({142, 100, 7}), cd, 1630u);
  d_open->setDoorId(2);
  d_open->setActionId(1030);
  addItem(map.getTile({143, 100, 7}), cd, 5647u);

  // Station 7: House "Oak Cottage" (100..103, 110..113, 7)
  auto house = std::make_unique<House>(1);
  house->name = "Oak Cottage";
  house->town_id = 1;
  house->rent = 15000;
  house->is_guildhall = false;
  house->entry_position = Position{101, 114, 7};
  fillRectGround(map, cd, 100, 110, 103, 113, 7, 408u);
  for (int32_t y = 110; y <= 113; ++y) {
    for (int32_t x = 100; x <= 103; ++x) {
      map.getTile({x, y, 7})->setHouseId(1);
      house->addTile(Position{x, y, 7});
    }
  }
  addItem(map.getTile({101, 113, 7}), cd, 1628u)->setDoorId(1);
  map.addHouse(std::move(house));

  // Station 8: GuildHall "Crystal Guildhall" (110..114, 110..113, 7)
  auto gh = std::make_unique<House>(2);
  gh->name = "Crystal Guildhall";
  gh->town_id = 1;
  gh->rent = 120000;
  gh->is_guildhall = true;
  gh->entry_position = Position{112, 114, 7};
  fillRectGround(map, cd, 110, 110, 114, 113, 7, 409u);
  for (int32_t y = 110; y <= 113; ++y) {
    for (int32_t x = 110; x <= 114; ++x) {
      map.getTile({x, y, 7})->setHouseId(2);
      gh->addTile(Position{x, y, 7});
    }
  }
  addItem(map.getTile({112, 113, 7}), cd, 1628u)->setDoorId(1);
  map.addHouse(std::move(gh));

  // Station 9: Depot & Mail (124..126, 112, 7) — locker depot_id=1 ("Showcase City (#1)"),
  // depot chest depot_id=0 ("No Town", zero container grid), mailbox aid=1301
  auto *t_dep = ensureGroundTile(map, cd, Position{124, 112, 7}, 416u);
  addItem(t_dep, cd, 3497u)->setDepotId(1);
  addItem(ensureGroundTile(map, cd, Position{125, 112, 7}, 416u), cd, 3502u)
      ->setDepotId(0);
  addItem(ensureGroundTile(map, cd, Position{126, 112, 7}, 416u), cd, 3501u)
      ->setActionId(1301);

  // Station 10: Normal Teleport (134, 112, 7) -> Temple
  auto *t_tp = ensureGroundTile(map, cd, Position{134, 112, 7}, 410u);
  addItem(t_tp, cd, 1949u)->setTeleportDestination(Position{100, 100, 7});

  // Station 11: Edge-case teleports ({0,10,7}, {10,0,7}, {0,0,7}) & edge waypoints ({1,10,7}, {10,1,7})
  addItem(ensureGroundTile(map, cd, Position{140, 112, 7}, 410u), cd, 775u)
      ->setTeleportDestination(Position{0, 10, 7});
  addItem(ensureGroundTile(map, cd, Position{142, 112, 7}, 410u), cd, 775u)
      ->setTeleportDestination(Position{10, 0, 7});
  addItem(ensureGroundTile(map, cd, Position{144, 112, 7}, 410u), cd, 775u)
      ->setTeleportDestination(Position{0, 0, 7});

  addItem(ensureGroundTile(map, cd, Position{0, 10, 7}, 106u), cd, 1949u)
      ->setTeleportDestination(Position{100, 100, 7});
  addItem(ensureGroundTile(map, cd, Position{10, 0, 7}, 106u), cd, 1949u)
      ->setTeleportDestination(Position{100, 100, 7});
  addItem(ensureGroundTile(map, cd, Position{0, 0, 7}, 106u), cd, 1949u)
      ->setTeleportDestination(Position{100, 100, 7});
  ensureGroundTile(map, cd, Position{1, 10, 7}, 106u);
  ensureGroundTile(map, cd, Position{10, 1, 7}, 106u);
  map.addWaypoint("WestEdgeX1", Position{1, 10, 7});
  map.addWaypoint("NorthEdgeY1", Position{10, 1, 7});

  // Station 12: Multi-Waypoint stacked tile (100, 124, 7)
  ensureGroundTile(map, cd, Position{100, 124, 7}, 409u);
  map.addWaypoint("GalleryAlpha", Position{100, 124, 7});
  map.addWaypoint("GalleryBeta", Position{100, 124, 7});

  // Station 13: Standard Container <32 (110, 124, 7): 2854 cap 20 w/ 6 items
  auto *t_bag = ensureGroundTile(map, cd, Position{110, 124, 7}, 408u);
  auto *bag = addItem(t_bag, cd, 2854u);
  const std::array<std::pair<uint32_t, uint16_t>, 6> bag_items{{
      {3031u, 100u}, {3035u, 50u}, {3447u, 100u},
      {3585u, 12u},  {266u, 1u},   {268u, 1u},
  }};
  for (const auto &[sid, cnt] : bag_items) {
    auto child = std::make_unique<Item>(sid, cnt);
    child->setType(cd.getItemTypeByServerId(sid));
    bag->addContainerItem(std::move(child));
  }

  // Station 14: Container Overflow >32 (118, 124, 7): 11698 cap 60 w/ 38 items -> 32 shown + "+28"
  auto *t_loot = ensureGroundTile(map, cd, Position{118, 124, 7}, 408u);
  auto *loot = addItem(t_loot, cd, 11698u);
  constexpr std::array<uint32_t, 14> kFillerIds{{
      3031u, 3035u, 3043u, 3446u, 3447u, 3492u, 3585u,
      3600u, 3577u, 3582u, 3030u, 3042u, 266u,  268u,
  }};
  for (int i = 0; i < 38; ++i) {
    const uint32_t sid = kFillerIds[static_cast<size_t>(i) % kFillerIds.size()];
    auto child = std::make_unique<Item>(sid, static_cast<uint16_t>((i % 5) * 10 + 5));
    child->setType(cd.getItemTypeByServerId(sid));
    loot->addContainerItem(std::move(child));
  }

  // Station 15: Multi-entity stacked tile -> SEPARATE vertically stacked cards!
  auto *t_multi = ensureGroundTile(map, cd, Position{126, 124, 7}, 410u);
  t_multi->getGround()->setActionId(1400);
  map.addWaypoint("BusyHub", Position{126, 124, 7});
  addItem(t_multi, cd, 1949u)->setTeleportDestination(Position{100, 100, 7});
  addItem(t_multi, cd, 2821u)->setText("Stacked book card");
  auto *multi_bag = addItem(t_multi, cd, 2854u);
  for (uint32_t sid : {3031u, 3043u}) {
    auto child = std::make_unique<Item>(sid, 10u);
    child->setType(cd.getItemTypeByServerId(sid));
    multi_bag->addContainerItem(std::move(child));
  }
  addItem(t_multi, cd, 3505u)->setText("Stacked letter card");
  addItem(t_multi, cd, 2027u)->setActionId(1506);

  // Bare 3031 x100 emits no card; 3043 x5 with aid=1505 shows x5 in subtitle (134, 124, 7)
  auto *t_stk = ensureGroundTile(map, cd, Position{134, 124, 7}, 416u);
  addItem(t_stk, cd, 3031u, 100u);
  addItem(t_stk, cd, 3043u, 5u)->setActionId(1505);

  // Station 16: OTBM v5 dual-cluster & overlapping Zones + split Monster/NPC spawns + z=6 overhang
  auto *zs = map.getCanaryZoneStore();
  zs->addZone(1, "Arena Zone");
  zs->addZone(2, "Sanctuary Zone");
  for (int32_t y = 134; y <= 137; ++y) {
    for (int32_t x = 100; x <= 103; ++x) {
      zs->addZoneId(Position{x, y, 7}, 1);
    }
    for (int32_t x = 108; x <= 111; ++x) {
      zs->addZoneId(Position{x, y, 7}, 1);
    }
    for (int32_t x = 110; x <= 113; ++x) {
      zs->addZoneId(Position{x, y, 7}, 2); // overlaps Arena on x=110..111
    }
  }

  // Split Monster spawn (radius >= 1, spawntime >= 10)
  const Position p_mon_sp{120, 136, 7};
  map.getTile(p_mon_sp)->setSpawn(std::make_unique<Spawn>(p_mon_sp, 2, SpawnKind::Monster));
  auto dragon = std::make_unique<Creature>("Dragon", 60, 1, false);
  dragon->setPosition({119, 136, 7});
  map.getTile({119, 136, 7})->setCreature(std::move(dragon));
  auto demon = std::make_unique<Creature>("Demon", 90, 1, false);
  demon->setPosition({121, 136, 7});
  map.getTile({121, 136, 7})->setCreature(std::move(demon));

  // Split NPC spawn (radius >= 1, spawntime >= 10)
  const Position p_npc_sp{128, 136, 7};
  map.getTile(p_npc_sp)->setSpawn(std::make_unique<Spawn>(p_npc_sp, 2, SpawnKind::Npc));
  auto sam = std::make_unique<Creature>("Sam", 60, 1, true);
  sam->setPosition({127, 136, 7});
  map.getTile({127, 136, 7})->setCreature(std::move(sam));
  auto xodet = std::make_unique<Creature>("Xodet", 60, 1, true);
  xodet->setPosition({129, 136, 7});
  map.getTile({129, 136, 7})->setCreature(std::move(xodet));

  // z=6 flat-roof overhang station covering part of temple
  fillRectGround(map, cd, 100, 100, 104, 104, 6, 5045u);
  addItem(map.getTile({102, 102, 6}), cd, 2598u)->setText("Upper Floor Card (z=6)");
}

void selfVerifyOutput(const CliOptions &opts, const ClientDataService &cd) {
  if (GzipCodec::isGzipFile(opts.output_path) != opts.gzip) {
    throw std::runtime_error("GZIP compression header mismatch on output map");
  }
  const auto read_res =
      OtbmReader::read(opts.output_path, &cd.getItemDefinitionStore());
  if (!read_res.success || !read_res.map) {
    throw std::runtime_error("Self-verify OtbmReader::read failed: " +
                             read_res.error);
  }
  const auto &loaded = *read_res.map;
  if (loaded.getVersion().otbm_version != toRawOtbmVersion(OtbmVersion::V5)) {
    throw std::runtime_error("Self-verify failed: OTBM version is not V5");
  }
  const fs::path dir = opts.output_path.parent_path();
  const std::string stem = Utils::fromUtf8Path(opts.output_path.stem());
  for (const std::string_view suffix : {"-house.xml", "-zones.xml",
                                        "-monster.xml", "-npc.xml"}) {
    const fs::path sidecar =
        dir / Utils::toUtf8Path(stem + std::string(suffix));
    std::error_code ec;
    if (!fs::is_regular_file(sidecar, ec)) {
      throw std::runtime_error("Missing expected sidecar: " +
                               Utils::fromUtf8Path(sidecar));
    }
  }
  if (loaded.getTowns().size() != 1u || loaded.getHouses().size() != 2u ||
      loaded.getWaypoints().size() < 5u || !loaded.getCanaryZoneStore() ||
      loaded.getCanaryZoneStore()->getUsedZoneIds().size() != 2u) {
    throw std::runtime_error("Self-verify failed: unexpected entity counts");
  }
  std::cout << "Self-verify OK: " << Utils::fromUtf8Path(opts.output_path)
            << " | towns=" << loaded.getTowns().size()
            << " houses=" << loaded.getHouses().size()
            << " waypoints=" << loaded.getWaypoints().size()
            << " zones=" << loaded.getCanaryZoneStore()->getUsedZoneIds().size()
            << " gzip=" << (opts.gzip ? "true" : "false") << '\n';
}

} // namespace

int main(int argc, char *argv[]) try {
  const CliOptions opts = parseArgs(argc, argv);
  ClientDataService cd;
  requireCatalogLoaded(opts, cd);

  ChunkedMap map;
  buildGalleryMap(map, cd, opts.gzip);

  if (const fs::path parent = opts.output_path.parent_path(); !parent.empty()) {
    std::error_code ec;
    fs::create_directories(parent, ec);
    if (ec) {
      throw std::runtime_error("Failed to create output dir: " +
                               Utils::fromUtf8Path(parent));
    }
  }

  MapSavingService saver(&cd, nullptr);
  const auto res = saver.save(opts.output_path, map,
                              MapSaveOptions{
                                  .derive_fresh_sidecar_names = true,
                                  .emit_empty_sidecars = false,
                                  .waypoint_target = OtbmWriteTarget::Otbm,
                              });
  if (!res.success) {
    throw std::runtime_error("MapSavingService::save failed: " + res.error);
  }

  selfVerifyOutput(opts, cd);
  return 0;
} catch (const std::exception &e) {
  std::cerr << "GenerateCardShowcaseMap FAILED: " << e.what() << '\n';
  return 1;
}
