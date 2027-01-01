#include "Domain/ChunkedMap.h"
#include "Domain/GamePreviewState.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "IO/ItemXmlReader.h"
#include "IO/Loader/SourceFragments.h"
#include "IO/OtbReader.h"
#include "IO/PreviewInteractionsTomlReader.h"
#include "IO/Readers/DatReaderBase.h"
#include "Services/ClientDataService.h"
#include "Services/GamePreview/PreviewItemResolver.h"
#include "Services/GamePreview/PreviewPathfinder.h"
#include "Services/GamePreview/PreviewPlayerSimulator.h"
#include "Services/GamePreview/TileTraversalRules.h"
#include "Services/ItemDefinitionResolver.h"
#include "Utils/PathUtf8.h"
#include "Tests/TestEntry.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Services::GamePreview;

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error(msg);
}

std::filesystem::path dataRoot() {
    return std::filesystem::path(PREVIEW_INTERACTIONS_SOURCE_DIR) / ".." / "data";
}

// Loads a real bundled OTB (optional) + items.xml into ClientDataService and applies
// data/preview_items.toml. Proves interactions work purely by attributes + IDs
// without any name/description heuristics across both 10.98 OTB and 15.25 Canary.
std::unique_ptr<Services::ClientDataService> loadCatalogFromDataPack(
    const std::filesystem::path& items_otb,
    const std::filesystem::path& items_xml,
    const std::filesystem::path& toml_path,
    bool strip_names_and_descriptions = false) {
    std::unordered_map<uint32_t, uint32_t> otb_client_id;
    std::unordered_map<uint32_t, Domain::ItemFlag> otb_flags;
    std::unordered_map<uint32_t, Domain::ItemGroup> otb_group;
    if (!items_otb.empty()) {
        auto otb = IO::OtbReader::read(items_otb);
        require(otb.success, "Failed to load " + Utils::fromUtf8Path(items_otb) + ": " + otb.error);
        for (const auto& frag : otb.items) {
            if (frag.server_id == 0) continue;
            otb_client_id[frag.server_id] = frag.client_id;
            otb_flags[frag.server_id] = frag.flags;
            otb_group[frag.server_id] = frag.group;
        }
    }

    auto xml = IO::ItemXmlReader::load(items_xml);
    require(xml.success, "Failed to load " + Utils::fromUtf8Path(items_xml) + ": " + xml.error);

    auto cd = std::make_unique<Services::ClientDataService>();
    auto& types = cd->getItemTypes();
    types.reserve(xml.items.size());
    for (const auto& frag : xml.items) {
        if (frag.server_id == 0) continue;
        Domain::ItemType it;
        it.server_id = frag.server_id;
        if (const auto cit = otb_client_id.find(frag.server_id); cit != otb_client_id.end()) {
            it.client_id = cit->second;
            it.flags = otb_flags[frag.server_id];
            it.group = otb_group[frag.server_id];
        } else {
            it.client_id = frag.client_id.value_or(frag.server_id);
        }
        Services::ItemDefinitionResolver::mergeXmlOverride(it, frag);
        if (strip_names_and_descriptions) {
            it.name.clear();
            it.description.clear();
        }
        types.push_back(std::move(it));
    }
    cd->rebuildItemIndexes();
    require(cd->loadPreviewItemsToml(toml_path),
            "loadPreviewItemsToml failed on " + Utils::fromUtf8Path(toml_path));
    return cd;
}

void testBundledTomlValidationLayeringAndClear() {
    const auto toml_path = dataRoot() / "preview_items.toml";
    auto res = IO::PreviewInteractionsTomlReader::loadFromFile(toml_path);
    require(res.success, "Bundled preview_items.toml failed: " + res.error);
    require(res.warnings.empty(), "Bundled preview_items.toml must have zero warnings");
    require(res.config.attributes.auto_detect_doors && res.config.attributes.auto_detect_decay_holes,
            "Bundled attribute flags must default to enabled");
    require(res.config.swimming.swim_look_type == 267, "default swim_look_type must be 267");

    // Malformed TOML returns clean error without crashing.
    auto bad = IO::PreviewInteractionsTomlReader::loadFromString("[server_ids\nbroken = ", "bad.toml");
    require(!bad.success && !bad.error.empty(), "Malformed TOML must report parse error");

    // Validation warnings catch unknown sections/keys, wrong types, swim_look_type=0, and low duration.
    auto warned = IO::PreviewInteractionsTomlReader::loadFromString(R"(
[override]
typo_key = [1]

[snow_footprints]
default_duration_ms = 250

[swimming]
swim_look_type = 0
enabled = "not_a_bool"
)", "warned.toml");
    require(warned.success, "Recoverable validation issues must still succeed with warnings");
    require(warned.warnings.size() >= 4,
            "Expected warnings for unknown section, low duration, lookType=0, bad bool");
    require(warned.config.snow_footprints.default_duration_ms ==
                Domain::PreviewSnowFootprintRules::kMinDurationMs,
            "Duration below minimum must clamp cleanly to kMinDurationMs");
    require(warned.config.swimming.swim_look_type == 267,
            "Invalid swim_look_type=0 must preserve previous valid lookType");

    // Custom TOML [server_ids] overrides work without recompiling C++.
    auto custom = IO::PreviewInteractionsTomlReader::loadFromString(R"(
[attributes]
auto_detect_doors = false
auto_detect_decay_holes = false

[swimming]
enabled = true
swim_look_type = 555

[server_ids]
up_ladders = [50001]
down_uses = [50002]
rope_spots = [50003]
static_door_ids = [50004]
swim_grounds = [50070]
hole_pairs = [[50010, 50011]]
light_pairs = [[50020, 50021]]
lever_pairs = [[50030, 50031]]
window_pairs = [[50040, 50041]]
pressure_switch_pairs = [[50050, 50051]]
snow_footprint_pairs = [[50060, 50061]]
)", "custom.toml");
    require(custom.success && custom.warnings.empty(), "Custom TOML overrides must parse cleanly");

    Services::ClientDataService cd;
    cd.setPreviewInteractionConfig(custom.config);
    const auto& cat = cd.getPreviewInteractions();
    require(cat.isUpLadder(50001) && cat.isDownUse(50002) && cat.isRopeSpot(50003) &&
                cat.isStaticDoor(50004),
            "Custom server_ids navigation/static_door overrides failed");
    require(cat.resolveOpenedHole(50010) == 50011, "Custom hole pair override failed");
    require(cat.resolveLightToggle(50020) == 50021 && cat.resolveLightToggle(50021) == 50020,
            "Custom light pair override failed");
    require(cat.resolveLeverToggle(50030) == 50031 && cat.resolveLeverToggle(50031) == 50030,
            "Custom lever pair override failed");
    require(cat.resolveDoorOrWindowToggle(50040) == 50041 &&
                cat.resolveDoorOrWindowToggle(50041) == 50040,
            "Custom window pair override failed");
    require(cat.resolvePressureSwitchToggle(50050) == 50051 &&
                cat.resolvePressureSwitchToggle(50051) == 50050,
            "Custom pressure switch pair override failed");
    const auto fp = cat.resolveSnowFootprint(50060);
    require(fp.has_value() && fp->target_id == 50061, "Custom snow footprint override failed");
    require(cat.isSwimGround(50070) && cat.getSwimLookType() == 555,
            "Custom swimming ground/lookType override failed");

    // Broken layered user TOML preserves base config; ClientDataService::clear() resets config to defaults!
    const auto tmp_bad = std::filesystem::temp_directory_path() / "tme_bad_preview_items.toml";
    {
        std::ofstream ofs(tmp_bad, std::ios::binary);
        ofs << "[broken\n";
    }
    require(!cd.loadPreviewItemsToml(tmp_bad, /*layer_on_existing=*/true),
            "Broken layered TOML must return false");
    require(cd.getPreviewInteractions().getSwimLookType() == 555 &&
                cd.getPreviewInteractions().isUpLadder(50001),
            "Broken layered user TOML must keep base config intact");
    std::error_code ec;
    std::filesystem::remove(tmp_bad, ec);

    cd.clear();
    cd.rebuildPreviewInteractions();
    require(cd.getPreviewInteractions().getSwimLookType() == 267 &&
                !cd.getPreviewInteractions().isUpLadder(50001),
            "ClientDataService::clear() must reset preview_interaction_config_ to defaults");

    // registerDoorTogglePair keeps PreviewInteractionCatalog in sync immediately.
    cd.registerDoorTogglePair(9100, 9101);
    require(cd.getPreviewInteractions().resolveDoorOrWindowToggle(9100) == 9101 &&
                cd.getPreviewInteractions().resolveDoorOrWindowToggle(9101) != 0,
            "registerDoorTogglePair must keep PreviewInteractionCatalog in sync");

    // buildAttributeDoors must never pair an adjacent door into a static_door_ids entry.
    {
        Services::ClientDataService sd_cd;
        Domain::ItemType d_closed, d_static_open;
        d_closed.server_id = 40001; d_closed.client_id = 40001;
        d_closed.group = Domain::ItemGroup::Door; d_closed.item_type = Domain::ItemTypeEnum::Door;
        d_closed.flags = Domain::ItemFlag::Unpassable | Domain::ItemFlag::BlockMissiles;
        d_static_open.server_id = 40002; d_static_open.client_id = 40002;
        d_static_open.group = Domain::ItemGroup::Door; d_static_open.item_type = Domain::ItemTypeEnum::Door;
        sd_cd.getItemTypes() = {d_closed, d_static_open};
        sd_cd.rebuildItemIndexes();
        Domain::PreviewInteractionConfig sd_cfg;
        sd_cfg.server_ids.static_door_ids = {40002};
        sd_cd.setPreviewInteractionConfig(std::move(sd_cfg));
        require(sd_cd.getPreviewInteractions().resolveDoorOrWindowToggle(40001) == 0 &&
                    sd_cd.getPreviewInteractions().resolveDoorOrWindowToggle(40002) == 0,
                "Adjacent door must NEVER auto-pair with a static_door_ids target");
    }

    std::cout << "[PASS] Bundled TOML, validation warnings, layering, clear() reset, & door sync\n";
}

void testReal1098OtbAndCanary1525ZeroNameHeuristics() {
    const auto toml_path = dataRoot() / "preview_items.toml";

    // 1) Real 10.98 items.otb + items.xml WITH ALL NAMES AND DESCRIPTIONS STRIPPED!
    // Proves 100% pure attribute + ID resolution (zero name/description heuristics!).
    auto cd1098 = loadCatalogFromDataPack(
        dataRoot() / "1098" / "items.otb",
        dataRoot() / "1098" / "items" / "items.xml",
        toml_path,
        /*strip_names_and_descriptions=*/true);
    const auto& c1098 = cd1098->getPreviewInteractions();

    // Lights (mapped via canonical client_ids -> 1098 OTB server_ids!)
    require(c1098.resolveLightToggle(2037) == 2038 && c1098.resolveLightToggle(2038) == 2037,
            "1098 wall lamp 2037 <-> 2038 must resolve via client_id [2907,2908]");
    require(c1098.resolveLightToggle(2050) == 2051 && c1098.resolveLightToggle(2051) == 2050,
            "1098 torch 2050 <-> 2051 must resolve via client_id [2920,2921]");
    require(c1098.resolveLightToggle(1479) == 1480 && c1098.resolveLightToggle(1480) == 1479,
            "1098 street lamp 1479 <-> 1480 must resolve via client_id [2108,2109]");
    require(c1098.resolveLightToggle(1786) == 1787 && c1098.resolveLightToggle(1788) == 1789 &&
                c1098.resolveLightToggle(6356) == 6357 && c1098.resolveLightToggle(6358) == 6359,
            "1098 ovens must resolve via client_ids");
    require(c1098.resolveLightToggle(1426) == 1425 && c1098.resolveLightToggle(1485) == 1484,
            "1098 campfire & coal basin must resolve via client_ids");
    require(c1098.resolveLightToggle(5928) == 0 && c1098.resolveLightToggle(7243) == 0,
            "Unlisted non-light items must never false-positive");

    // Hatch windows & non-door windows (resolved via client_ids!)
    require(c1098.resolveDoorOrWindowToggle(6436) == 6438 &&
                c1098.resolveDoorOrWindowToggle(6438) == 6436 &&
                c1098.resolveDoorOrWindowToggle(6437) == 6439 &&
                c1098.resolveDoorOrWindowToggle(6788) == 6790 &&
                c1098.resolveDoorOrWindowToggle(7025) == 7027 &&
                c1098.resolveDoorOrWindowToggle(7029) == 7031 &&
                c1098.resolveDoorOrWindowToggle(22838) == 22812 &&
                c1098.resolveDoorOrWindowToggle(22839) == 22813,
            "1098 hatch windows & closed/open windows must resolve via client_ids");

    // Levers
    require(c1098.resolveLeverToggle(1945) == 1946 && c1098.resolveLeverToggle(1946) == 1945 &&
                c1098.resolveLeverToggle(9825) == 9826 && c1098.resolveLeverToggle(10029) == 10030 &&
                c1098.resolveLeverToggle(23496) == 23500 && c1098.resolveLeverToggle(23500) == 23496,
            "1098 levers must resolve via client_ids");

    // Pressure switches
    require(c1098.resolvePressureSwitchToggle(426) == 425 &&
                c1098.resolvePressureSwitchToggle(425) == 426 &&
                c1098.resolvePressureSwitchToggle(416) == 417 &&
                c1098.resolvePressureSwitchToggle(446) == 447 &&
                c1098.resolvePressureSwitchToggle(3216) == 3217 &&
                c1098.resolvePressureSwitchToggle(11062) == 11063,
            "1098 pressure switches must resolve via client_ids");

    // Navigation & holes (client_ids + pure floorchange/decayTo attributes!)
    require(c1098.isUpLadder(1386) && c1098.isUpLadder(3678) && c1098.isUpLadder(5543) &&
                c1098.isUpLadder(8599) && c1098.isUpLadder(10035),
            "1098 up-ladders must resolve via client_ids");
    require(c1098.isDownUse(430) && c1098.isDownUse(8580) && c1098.isDownUse(23669) &&
                c1098.isDownUse(1369) && !c1098.isDownUse(23592),
            "1098 sewer grates & draw well must resolve via client_ids");
    require(c1098.isRopeSpot(384) && c1098.isRopeSpot(418) && c1098.isRopeSpot(23870),
            "1098 rope spots must resolve via client_ids");
    require(c1098.resolveOpenedHole(354) == 392 && c1098.resolveOpenedHole(461) == 462 &&
                c1098.resolveOpenedHole(468) == 469 && c1098.resolveOpenedHole(481) == 482 &&
                c1098.resolveOpenedHole(483) == 484 && c1098.resolveOpenedHole(9059) == 489 &&
                c1098.resolveOpenedHole(7932) == 7933 && c1098.resolveOpenedHole(8579) == 8585 &&
                c1098.resolveOpenedHole(9624) == 9625 && c1098.resolveOpenedHole(23712) == 23713,
            "All 1098 closed holes must resolve via decayTo attribute + TOML hole_pairs");
    require(c1098.resolveOpenedHole(293) == 0 && c1098.resolveOpenedHole(3310) == 0,
            "Already floorchange=down pitfalls (293, 3310) must NOT register as closed RMB holes");

    // Snow footprints (duration read from XML decayDuration attribute!) & swimming
    const auto snow1098 = c1098.resolveSnowFootprint(670);
    const auto snow_edge = c1098.resolveSnowFootprint(6580);
    require(snow1098.has_value() && snow1098->target_id == 6594 && snow1098->duration_ms == 10000,
            "1098 snow 670 -> 6594 (10s from XML duration) must resolve");
    require(snow_edge.has_value() && snow_edge->target_id == 6595,
            "1098 snow border 6580 -> 6595 must resolve");
    require(c1098.isSwimGround(4820) && c1098.isSwimGround(4825) &&
                !c1098.isSwimGround(4608) && !c1098.isSwimGround(4828),
            "1098 shallow water 4820..4825 must resolve via client_ids");

    // 2) Real 15.25 Canary/CrystalServer items.xml (client IDs == server IDs, ALSO with names stripped!)
    auto cd1525 = loadCatalogFromDataPack(
        {},
        dataRoot() / "1525-CrystalServer" / "items" / "items.xml",
        toml_path,
        /*strip_names_and_descriptions=*/true);
    const auto& c1525 = cd1525->getPreviewInteractions();
    require(c1525.resolveLightToggle(2907) == 2908 && c1525.resolveLightToggle(2108) == 2109 &&
                c1525.resolveLightToggle(2535) == 2536,
            "Canary 15.25 lights must resolve via canonical client_ids");
    require(c1525.resolveDoorOrWindowToggle(6435) == 6437 &&
                c1525.resolveDoorOrWindowToggle(7025) == 7027 &&
                c1525.resolveDoorOrWindowToggle(7027) == 7025 &&
                c1525.resolveDoorOrWindowToggle(33628) == 33630 &&
                c1525.resolveDoorOrWindowToggle(33638) == 33640 &&
                c1525.resolveDoorOrWindowToggle(33642) == 33644 &&
                c1525.resolveDoorOrWindowToggle(7029) == 7051 &&
                c1525.resolveDoorOrWindowToggle(7030) == 7052 &&
                c1525.resolveDoorOrWindowToggle(5302) == 0 && c1525.isStaticDoor(5302),
            "Canary 15.25 hatch windows & static_door_ids (5302) must resolve via client_ids");
    require(c1525.resolveLeverToggle(2772) == 2773 && c1525.resolveLeverToggle(21125) == 21129 &&
                c1525.resolveLeverToggle(27848) == 27849,
            "Canary 15.25 levers must resolve via client_ids");
    require(c1525.resolvePressureSwitchToggle(419) == 420 &&
                c1525.resolvePressureSwitchToggle(430) == 431 &&
                c1525.resolvePressureSwitchToggle(10145) == 10146,
            "Canary 15.25 pressure switches must resolve via client_ids");
    require(c1525.isUpLadder(1948) && c1525.isDownUse(435) && c1525.isRopeSpot(386),
            "Canary 15.25 ladders/grates/ropes must resolve via client_ids");
    require(c1525.resolveOpenedHole(593) == 594 && c1525.resolveOpenedHole(8708) == 8709 &&
                c1525.resolveOpenedHole(1080) == 0,
            "Canary 15.25 holes must resolve via decayTo + hole_pairs without registering open pitfall 1080");
    const auto snow1525 = c1525.resolveSnowFootprint(799);
    require(snow1525.has_value() && snow1525->target_id == 6594,
            "Canary 15.25 snow 799 -> 6594 must resolve");
    require(c1525.isSwimGround(4809) && !c1525.isSwimGround(629),
            "Canary 15.25 swimming ground must resolve via client_ids");

    // Static door ID 5302 (solid white stone wall window) MUST NOT become walkable on RMB!
    if (auto* w5302 = cd1525->getMutableItemDefinitionStore().getItemTypeByServerId(5302)) {
        w5302->flags = w5302->flags | Domain::ItemFlag::Unpassable;
    }
    Domain::ChunkedMap win_map;
    win_map.getOrCreateTile(10, 10, 7)->emplaceGround(799, cd1525->getItemTypeByServerId(799));
    {
        auto w = std::make_unique<Domain::Item>(5302);
        w->setType(cd1525->getItemTypeByServerId(5302));
        win_map.getTile(10, 10, 7)->addItem(std::move(w));
    }
    Domain::GamePreviewState win_state;
    win_state.player.pos = {10, 11, 7};
    win_state.player.spawned = true;
    require(!PreviewPlayerSimulator::requestRmbInteract(win_state, {10, 10, 7}, win_map, cd1525.get(), 1525),
            "RMB on static_door_ids item 5302 must be a no-op");
    require(!isTileWalkable(win_map, {10, 10, 7}, cd1525.get(), win_state.player.preview_overrides),
            "static_door_ids item 5302 must stay unpassable");

    std::cout << "[PASS] Real 10.98 OTB & 15.25 Canary pure attribute+ID resolution (zero name heuristics)\n";
}

void testRuntimeInteractionsSimulator() {
    Services::ClientDataService cd;
    auto makeT = [](uint32_t sid, uint32_t cid, Domain::ItemGroup grp = Domain::ItemGroup::None) {
        Domain::ItemType t;
        t.server_id = sid;
        t.client_id = cid;
        t.group = grp;
        return t;
    };

    auto grass = makeT(100, 100, Domain::ItemGroup::Ground);
    auto lamp_off = makeT(2037, 2907);
    auto lamp_on = makeT(2038, 2908); lamp_on.light_level = 6; lamp_on.light_color = 206;
    auto lever_a = makeT(1945, 2772);
    auto lever_b = makeT(1946, 2773);
    auto sw_raised = makeT(426, 431, Domain::ItemGroup::Ground);
    auto sw_pressed = makeT(425, 430, Domain::ItemGroup::Ground);
    auto snow_clean = makeT(670, 799, Domain::ItemGroup::Ground);
    auto snow_print = makeT(6594, 6594, Domain::ItemGroup::Ground);
    snow_print.decayTo = 670; snow_print.decay_target_known = true; snow_print.decayDuration = 10;
    auto water_swim = makeT(4820, 4809, Domain::ItemGroup::Ground);
    auto draw_well = makeT(1369, 1931);
    auto closed_hole = makeT(468, 593, Domain::ItemGroup::Ground);
    auto open_hole = makeT(469, 594, Domain::ItemGroup::Ground);
    open_hole.floor_change_down = true; open_hole.decayTo = 468; open_hole.decay_target_known = true;
    auto win_open = makeT(22812, 20441);
    win_open.flags = Domain::ItemFlag::Unpassable;
    auto win_closed = makeT(22838, 20467);
    win_closed.flags = Domain::ItemFlag::Unpassable | Domain::ItemFlag::BlockMissiles;
    auto rope_spot = makeT(384, 386, Domain::ItemGroup::Ground);

    cd.getItemTypes() = {grass, lamp_off, lamp_on, lever_a, lever_b, sw_raised, sw_pressed,
                         snow_clean, snow_print, water_swim, draw_well, closed_hole, open_hole,
                         win_open, win_closed, rope_spot};
    cd.rebuildItemIndexes();
    require(cd.loadPreviewItemsToml(dataRoot() / "preview_items.toml"),
            "Bundled preview_items.toml failed to load for simulator test");

    IO::ClientItem swim_outfit;
    swim_outfit.id = 267;
    swim_outfit.category = IO::DatCategory::Outfit;
    swim_outfit.sprite_ids = {999};
    cd.registerOutfitData(swim_outfit);

    Domain::ChunkedMap map;
    for (int x = 1; x <= 10; ++x) {
        map.getOrCreateTile(x, 5, 7)->emplaceGround(100, cd.getItemTypeByServerId(100));
    }
    map.getOrCreateTile(2, 5, 7)->emplaceGround(426, cd.getItemTypeByServerId(426));
    {
        auto it = std::make_unique<Domain::Item>(2037);
        it->setType(cd.getItemTypeByServerId(2037));
        map.getTile(2, 5, 7)->addItem(std::move(it));
    }
    {
        auto it = std::make_unique<Domain::Item>(1945);
        it->setType(cd.getItemTypeByServerId(1945));
        map.getTile(3, 5, 7)->addItem(std::move(it));
    }
    map.getOrCreateTile(4, 5, 7)->emplaceGround(670, cd.getItemTypeByServerId(670));
    map.getOrCreateTile(5, 5, 7)->emplaceGround(4820, cd.getItemTypeByServerId(4820));
    {
        auto it = std::make_unique<Domain::Item>(1369);
        it->setType(cd.getItemTypeByServerId(1369));
        map.getTile(7, 5, 7)->addItem(std::move(it));
        map.getOrCreateTile(7, 5, 8)->emplaceGround(100, cd.getItemTypeByServerId(100));
    }
    map.getOrCreateTile(8, 5, 7)->emplaceGround(468, cd.getItemTypeByServerId(468));
    map.getOrCreateTile(8, 5, 8)->emplaceGround(100, cd.getItemTypeByServerId(100));
    {
        auto it = std::make_unique<Domain::Item>(22838);
        it->setType(cd.getItemTypeByServerId(22838));
        map.getTile(9, 5, 7)->addItem(std::move(it));
    }
    map.getOrCreateTile(10, 5, 8)->emplaceGround(384, cd.getItemTypeByServerId(384));
    map.getOrCreateTile(10, 6, 7)->emplaceGround(100, cd.getItemTypeByServerId(100));

    Domain::GamePreviewState state;
    state.player.pos = {1, 5, 7};
    state.player.spawned = true;
    state.player.outfit.lookType = 128;
    state.player.outfit.lookMount = 368;
    state.player.outfit.lookAddons = 3;

    auto rmbInteract = [&](const Domain::Position& target) -> bool {
        if (!PreviewPlayerSimulator::requestRmbInteract(state, target, map, &cd, 1098)) {
            return false;
        }
        for (int i = 0; i < 40 && (state.player.walking || state.player.has_pending_rmb); ++i) {
            PreviewPlayerSimulator::update(state, map, &cd, 1098, 200);
        }
        return !state.player.walking && !state.player.has_pending_rmb;
    };

    // 1. Toggle wall lamp ON at (2,5) via RMB, then step onto switch (2,5) -> triggers ON ARRIVAL!
    require(rmbInteract({2, 5, 7}),
            "RMB wall lamp toggle ON failed");
    const auto* ov2 = state.player.preview_overrides.findItem(packTilePos({2, 5, 7}), 2037);
    require(ov2 && ov2->target_server_id == 2038, "Wall lamp must override 2037 -> 2038");

    require(PreviewPlayerSimulator::requestStep(state, DIR_EAST, map, &cd, 1098),
            "Step onto switch tile (2,5) failed");
    require(!state.player.preview_overrides.hasItem(packTilePos({2, 5, 7}), 426),
            "Switch must NOT depress at t=0 before player visually arrives");
    PreviewPlayerSimulator::update(state, map, &cd, 1098, 2000);
    const auto* sw_ov = state.player.preview_overrides.findItem(packTilePos({2, 5, 7}), 426);
    require(sw_ov && sw_ov->target_server_id == 425 && sw_ov->clear_on_step_out,
            "Arriving on 426 must depress switch -> 425");
    require(state.player.preview_overrides.hasItem(packTilePos({2, 5, 7}), 2037),
            "Stepping onto switch must preserve sibling wall lamp override");

    // Pull lever at (3,5), then step off switch onto (3,5) -> switch pops up on arrival!
    require(rmbInteract({3, 5, 7}),
            "RMB lever pull failed");
    const auto* lev_ov = state.player.preview_overrides.findItem(packTilePos({3, 5, 7}), 1945);
    require(lev_ov && lev_ov->target_server_id == 1946, "Lever must toggle 1945 -> 1946");
    require(PreviewPlayerSimulator::requestStep(state, DIR_EAST, map, &cd, 1098),
            "Step off switch onto (3,5) failed");
    require(state.player.preview_overrides.hasItem(packTilePos({2, 5, 7}), 426),
            "Switch must remain depressed while player is still mid-step");
    PreviewPlayerSimulator::update(state, map, &cd, 1098, 2000);
    require(!state.player.preview_overrides.hasItem(packTilePos({2, 5, 7}), 426),
            "Arriving off switch must restore 426");
    require(state.player.preview_overrides.hasItem(packTilePos({2, 5, 7}), 2037),
            "Stepping off switch must NOT extinguish sibling wall lamp");

    // Toggle wall lamp OFF again
    require(rmbInteract({2, 5, 7}),
            "RMB wall lamp toggle OFF failed");
    require(!state.player.preview_overrides.hasItem(packTilePos({2, 5, 7}), 2037),
            "Second RMB must restore wall lamp to unlit");

    // 2. Step onto snow (4,5) -> footprint spawns ON ARRIVAL and decays after 10s (XML duration)!
    require(PreviewPlayerSimulator::requestStep(state, DIR_EAST, map, &cd, 1098),
            "Step onto snow (4,5) failed");
    require(!state.player.preview_overrides.hasItem(packTilePos({4, 5, 7}), 670),
            "Snow footprint must NOT appear before visual arrival");
    PreviewPlayerSimulator::update(state, map, &cd, 1098, 2000);
    const auto* fp_ov = state.player.preview_overrides.findItem(packTilePos({4, 5, 7}), 670);
    require(fp_ov && fp_ov->target_server_id == 6594 && fp_ov->remaining_ms.has_value(),
            "Arriving on snow must leave timed footprint 670 -> 6594");
    PreviewPlayerSimulator::update(state, map, &cd, 1098, 5000);
    require(state.player.preview_overrides.hasItem(packTilePos({4, 5, 7}), 670),
            "Snow footprint must still be visible after 5s");
    PreviewPlayerSimulator::update(state, map, &cd, 1098, 6000);
    require(!state.player.preview_overrides.hasItem(packTilePos({4, 5, 7}), 670),
            "Snow footprint must decay back to clean snow after 10s");

    // 3. Step into shallow water (5,5) -> swimming triggers ON ARRIVAL, restores on land!
    require(!state.player.swimming, "Player must not swim on snow");
    require(PreviewPlayerSimulator::requestStep(state, DIR_EAST, map, &cd, 1098),
            "Step into shallow water (5,5) failed");
    PreviewPlayerSimulator::update(state, map, &cd, 1098, 16);
    require(!state.player.swimming, "Player must NOT switch to swim outfit mid-step before arrival");
    PreviewPlayerSimulator::update(state, map, &cd, 1098, 2000);
    require(state.player.swimming, "Player must enter swimming state upon arriving on shallow water");
    const Domain::Outfit swim_eff = resolveEffectivePlayerOutfit(state.player, &cd);
    require(swim_eff.lookType == 267 && swim_eff.lookMount == 0 && swim_eff.lookAddons == 0,
            "Swimming effective outfit must use swim_look_type with mount/addons cleared");
    require(state.player.outfit.lookType == 128 && state.player.outfit.lookMount == 368,
            "Swimming must NEVER mutate player's saved profile outfit");
    require(PreviewPlayerSimulator::requestStep(state, DIR_EAST, map, &cd, 1098),
            "Step onto dry grass (6,5) failed");
    PreviewPlayerSimulator::update(state, map, &cd, 1098, 2000);
    require(!state.player.swimming &&
                resolveEffectivePlayerOutfit(state.player, &cd).lookType == 128,
            "Leaving water must restore normal player outfit");

    // 4. teleportTo() onto switch depresses it, teleportTo() off clears it
    PreviewPlayerSimulator::teleportTo(state, {2, 5, 7}, &map, &cd);
    require(state.player.preview_overrides.hasItem(packTilePos({2, 5, 7}), 426),
            "teleportTo() onto pressure switch must depress it");
    PreviewPlayerSimulator::teleportTo(state, {6, 5, 7}, &map, &cd);
    require(!state.player.preview_overrides.hasItem(packTilePos({2, 5, 7}), 426),
            "teleportTo() off pressure switch must release it");

    // 5. RMB draw well (7,5) descends to (7,5,8), and opening hole while standing on it drops player!
    require(rmbInteract({7, 5, 7}) &&
                state.player.pos == Domain::Position(7, 5, 8),
            "RMB draw well 1369 must descend to (7,5,8)");
    PreviewPlayerSimulator::teleportTo(state, {8, 5, 7}, &map, &cd);
    require(rmbInteract({8, 5, 7}) &&
                state.player.pos == Domain::Position(8, 5, 8),
            "Opening closed hole 468 while standing on it must immediately drop player to z+1");

    // 6. Window (22838 <-> 22812) toggles via RMB without becoming walkable
    PreviewPlayerSimulator::teleportTo(state, {9, 6, 7}, &map, &cd);
    require(rmbInteract({9, 5, 7}),
            "RMB on window 22838 must toggle");
    const auto* w_ov = state.player.preview_overrides.findItem(packTilePos({9, 5, 7}), 22838);
    require(w_ov && w_ov->target_server_id == 22812 &&
                !isTileWalkable(map, {9, 5, 7}, &cd, state.player.preview_overrides),
            "Opened window must map to 22812 and stay unpassable");

    // 7. End-to-end non-adjacent auto-walk RMB: walk from (1,5,7) to (2,5,7) and toggle lever at (3,5,7) OFF
    PreviewPlayerSimulator::teleportTo(state, {1, 5, 7}, &map, &cd);
    require(rmbInteract({3, 5, 7}) &&
                state.player.pos == Domain::Position(2, 5, 7) &&
                !state.player.preview_overrides.hasItem(packTilePos({3, 5, 7}), 1945),
            "Non-adjacent requestRmbInteract + update must auto-walk and toggle lever on arrival");

    // 8. Rope spot (384) climbs up; clearing rope_spots in TOML disables it cleanly!
    PreviewPlayerSimulator::teleportTo(state, {10, 5, 8}, &map, &cd);
    require(rmbInteract({10, 5, 8}) &&
                state.player.pos.z == 7,
            "Rope spot 384 must ascend to z-1");
    auto no_rope_cfg = Domain::PreviewInteractionConfig::makeAttributeDefaults();
    cd.setPreviewInteractionConfig(no_rope_cfg);
    PreviewPlayerSimulator::teleportTo(state, {10, 5, 8}, &map, &cd);
    require(!rmbInteract({10, 5, 8}),
            "Empty rope_spots in config must disable ID-based rope spot RMB");

    std::cout << "[PASS] Runtime simulator: arrival timing, lights, levers, switches, snow, swim, holes, windows, ropes\n";
}

void testAllFourItemDataSources() {
    const auto toml_path = dataRoot() / "preview_items.toml";

    // Build minimal DatResult with canonical client IDs (ladder 1948, lamp 2907/2908,
    // hole 593/594, switch 419/420, swim 4809) — NO items.xml, NO names!
    IO::DatResult dat;
    for (uint32_t cid : {1948u, 2907u, 2908u, 593u, 594u, 419u, 420u, 4809u}) {
        IO::ClientItem ci;
        ci.id = cid;
        ci.category = IO::DatCategory::Item;
        dat.items.push_back(ci);
    }

    auto verifyMode = [&](Domain::ItemDataSource src,
                          const std::vector<IO::ServerItemFragment>& frags,
                          uint16_t exp_ladder, uint16_t exp_lamp_off, uint16_t exp_lamp_on,
                          uint16_t exp_hole_closed, uint16_t exp_hole_open,
                          uint16_t exp_sw_a, uint16_t exp_sw_b, uint16_t exp_swim,
                          const char* label) {
        Services::ClientDataService cd;
        cd.getItemTypes() = Services::ItemDefinitionResolver::resolve(src, frags, dat);
        cd.rebuildItemIndexes();
        require(cd.loadPreviewItemsToml(toml_path), std::string("TOML load failed for ") + label);
        const auto& cat = cd.getPreviewInteractions();
        require(cat.isUpLadder(exp_ladder), std::string(label) + ": ladder failed");
        require(cat.resolveLightToggle(exp_lamp_off) == exp_lamp_on &&
                    cat.resolveLightToggle(exp_lamp_on) == exp_lamp_off,
                std::string(label) + ": light pair failed");
        require(cat.resolveOpenedHole(exp_hole_closed) == exp_hole_open,
                std::string(label) + ": hole pair failed");
        require(cat.resolvePressureSwitchToggle(exp_sw_a) == exp_sw_b,
                std::string(label) + ": pressure switch failed");
        require(cat.isSwimGround(exp_swim), std::string(label) + ": swim ground failed");
    };

    // 1) DAT-only (Tibia.dat + Tibia.spr) -> server_id == client_id
    verifyMode(Domain::ItemDataSource::DAT, {},
               1948, 2907, 2908, 593, 594, 419, 420, 4809, "DAT+SPR");
    // 2) Protobuf (appearances.dat + catalog-content.json) -> server_id == client_id
    verifyMode(Domain::ItemDataSource::Protobuf, {},
               1948, 2907, 2908, 593, 594, 419, 420, 4809, "Protobuf");
    // 3) SRV (items.srv + Tibia.dat + Tibia.spr) -> server_id == client_id == typeid
    std::vector<IO::ServerItemFragment> srv_frags;
    for (uint32_t id : {1948u, 2907u, 2908u, 593u, 594u, 419u, 420u, 4809u}) {
        IO::ServerItemFragment f;
        f.server_id = id;
        f.client_id = id;
        srv_frags.push_back(f);
    }
    verifyMode(Domain::ItemDataSource::SRV, srv_frags,
               1948, 2907, 2908, 593, 594, 419, 420, 4809, "SRV");
    // 4) OTB (items.otb + Tibia.dat + Tibia.spr) -> remapped server_id != client_id
    std::vector<IO::ServerItemFragment> otb_frags = {
        {.server_id = 1386, .client_id = 1948},
        {.server_id = 2037, .client_id = 2907},
        {.server_id = 2038, .client_id = 2908},
        {.server_id = 468,  .client_id = 593},
        {.server_id = 469,  .client_id = 594},
        {.server_id = 416,  .client_id = 419},
        {.server_id = 417,  .client_id = 420},
        {.server_id = 4820, .client_id = 4809},
    };
    verifyMode(Domain::ItemDataSource::OTB, otb_frags,
               1386, 2037, 2038, 468, 469, 416, 417, 4820, "OTB");

    std::cout << "[PASS] All 4 ItemDataSource modes (DAT+SPR, Protobuf, SRV, OTB) resolve preview_items.toml\n";
}

} // namespace

TME_TEST_MAIN(PreviewInteractionsTests) {
    try {
        testBundledTomlValidationLayeringAndClear();
        testReal1098OtbAndCanary1525ZeroNameHeuristics();
        testRuntimeInteractionsSimulator();
        testAllFourItemDataSources();
        std::cout << "All PreviewInteractionsTests passed.\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[FAIL] " << e.what() << "\n";
        return 1;
    }
}
