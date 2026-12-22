#include "SpawnXmlReader.h"
#include "Core/Config.h"
#include "Domain/Creature.h"
#include "IO/SidecarPathUtils.h"
#include <pugixml.hpp>
#include <spdlog/spdlog.h>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>

namespace MapEditor {
namespace IO {

namespace {

std::string toAsciiLower(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (unsigned char c : input) {
        if (c >= 'A' && c <= 'Z') {
            out.push_back(static_cast<char>(c - 'A' + 'a'));
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

bool fitsInt32(int64_t v) noexcept {
    return v >= std::numeric_limits<int32_t>::min() &&
           v <= std::numeric_limits<int32_t>::max();
}

} // namespace

SpawnXmlReader::Result SpawnXmlReader::read(const std::filesystem::path& path,
                                            Domain::ChunkedMap& map,
                                            SpawnKindFilter filter) {
    Result result;
    const std::string path_utf8 = fromUtf8Path(path);

    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) {
        result.error = ec ? ("Failed to access file '" + path_utf8 + "': " + ec.message())
                          : ("File not found: " + path_utf8);
        return result;
    }

    pugi::xml_document doc;
    pugi::xml_parse_result parseResult = doc.load_file(path.c_str());
    if (!parseResult) {
        result.error = "XML parse error at offset " +
                       std::to_string(parseResult.offset) + ": " +
                       parseResult.description();
        return result;
    }

    pugi::xml_node root;
    const char* spawnTag = nullptr;
    if ((root = doc.child("spawns"))) {
        spawnTag = "spawn";
    } else if ((root = doc.child("monsters"))) {
        spawnTag = "monster";
    } else if ((root = doc.child("npcs"))) {
        spawnTag = "npc";
    } else {
        result.error = "Invalid root node: expected <spawns>, <monsters>, or <npcs>";
        return result;
    }

    for (pugi::xml_node spawnNode : root.children(spawnTag)) {
        const int center_x = spawnNode.attribute("centerx").as_int(0);
        const int center_y = spawnNode.attribute("centery").as_int(0);
        const int center_z = spawnNode.attribute("centerz").as_int(0);

        if (center_x <= 0 || center_y <= 0 || center_z < 0 || center_z > 15) {
            spdlog::warn("SpawnXmlReader: Invalid spawn center ({},{},{}) in '{}', skipping",
                         center_x, center_y, center_z, path_utf8);
            continue;
        }

        int radius = spawnNode.attribute("radius").as_int(0);
        if (radius < 1) {
            spdlog::warn("SpawnXmlReader: Invalid spawn radius ({}) at {},{},{} in '{}', skipping",
                         radius, center_x, center_y, center_z, path_utf8);
            continue;
        }
        if (radius > Config::Spawn::MAX_RADIUS) {
            spdlog::warn("SpawnXmlReader: Clamping spawn radius ({}) to {} at {},{},{} in '{}'",
                         radius, Config::Spawn::MAX_RADIUS, center_x, center_y, center_z, path_utf8);
            radius = Config::Spawn::MAX_RADIUS;
        }

        const Domain::Position spawnPos(center_x, center_y, static_cast<int16_t>(center_z));
        auto* centerTile = map.getTile(spawnPos);
        if (!centerTile) {
            centerTile = map.getOrCreateTile(spawnPos);
        }
        if (!centerTile) {
            spdlog::warn("SpawnXmlReader: Could not access tile for spawn at {},{},{}",
                         spawnPos.x, spawnPos.y, spawnPos.z);
            continue;
        }

        const Domain::SpawnKind incomingKind =
            (filter == SpawnKindFilter::MonstersOnly || std::string_view(spawnTag) == "monster")
                ? Domain::SpawnKind::Monster
                : ((filter == SpawnKindFilter::NpcsOnly || std::string_view(spawnTag) == "npc")
                       ? Domain::SpawnKind::Npc
                       : (Domain::SpawnKind::Monster | Domain::SpawnKind::Npc));
        if (auto* existingSpawn = centerTile->getSpawn()) {
            const bool hadMonsters = existingSpawn->hasMonsters();
            const bool hadNpcs = existingSpawn->hasNpcs();
            existingSpawn->kinds |= incomingKind;
            if (Domain::hasFlag(incomingKind, Domain::SpawnKind::Npc)) {
                existingSpawn->npc_radius =
                    hadNpcs ? std::max(existingSpawn->npc_radius, radius) : radius;
            }
            if (Domain::hasFlag(incomingKind, Domain::SpawnKind::Monster)) {
                existingSpawn->radius =
                    hadMonsters ? std::max(existingSpawn->radius, radius) : radius;
            } else if (!hadMonsters) {
                existingSpawn->radius = existingSpawn->npc_radius > 0
                                            ? existingSpawn->npc_radius
                                            : std::max(existingSpawn->radius, radius);
            } else if (existingSpawn->radius == 0) {
                existingSpawn->radius = radius;
            }
        } else {
            const int32_t npcRad =
                Domain::hasFlag(incomingKind, Domain::SpawnKind::Npc) ? radius : 0;
            centerTile->setSpawn(
                std::make_unique<Domain::Spawn>(spawnPos, radius, incomingKind, npcRad));
            result.spawns_loaded++;
        }

        for (pugi::xml_node creatureNode : spawnNode.children()) {
            const std::string tagName = toAsciiLower(creatureNode.name());
            if (tagName != "monster" && tagName != "npc") {
                continue;
            }

            const bool is_npc = (tagName == "npc");
            if (filter == SpawnKindFilter::MonstersOnly && is_npc) {
                continue;
            }
            if (filter == SpawnKindFilter::NpcsOnly && !is_npc) {
                continue;
            }

            const std::string name = creatureNode.attribute("name").as_string();
            if (name.empty()) {
                spdlog::warn("SpawnXmlReader: Creature missing name at spawn {},{},{}",
                             spawnPos.x, spawnPos.y, spawnPos.z);
                continue;
            }

            const auto xAttr = creatureNode.attribute("x");
            const auto yAttr = creatureNode.attribute("y");
            if (!xAttr || !yAttr) {
                spdlog::warn("SpawnXmlReader: Creature '{}' missing x/y offset at spawn {},{},{}",
                             name, spawnPos.x, spawnPos.y, spawnPos.z);
                continue;
            }

            int spawn_time = creatureNode.attribute("spawntime").as_int(0);
            if (spawn_time <= 0) {
                spdlog::warn("SpawnXmlReader: Creature '{}' has invalid spawntime ({}) at spawn {},{},{} - defaulting to {}",
                             name, spawn_time, spawnPos.x, spawnPos.y, spawnPos.z, Config::Spawn::DEFAULT_SPAWN_TIME);
                spawn_time = Config::Spawn::DEFAULT_SPAWN_TIME;
            }

            int direction = 2;
            if (const auto dirAttr = creatureNode.attribute("direction")) {
                direction = dirAttr.as_int(-1);
                if (direction < 0 || direction > 3) {
                    spdlog::warn("SpawnXmlReader: Creature '{}' has invalid direction ({}) at spawn {},{},{}",
                                 name, direction, spawnPos.x, spawnPos.y, spawnPos.z);
                    continue;
                }
            }

            const int64_t cx = static_cast<int64_t>(spawnPos.x) + xAttr.as_llong(0);
            const int64_t cy = static_cast<int64_t>(spawnPos.y) + yAttr.as_llong(0);
            const int cz = creatureNode.attribute("z")
                               ? creatureNode.attribute("z").as_int(-1)
                               : center_z;

            if (!fitsInt32(cx) || !fitsInt32(cy) || cx <= 0 || cy <= 0 || cz < 0 || cz > 15) {
                spdlog::warn("SpawnXmlReader: Creature '{}' has invalid position ({},{},{})",
                             name, cx, cy, cz);
                continue;
            }

            const Domain::Position creaturePos(
                static_cast<int32_t>(cx), static_cast<int32_t>(cy), static_cast<int16_t>(cz));

            auto* creatureTile = (creaturePos == spawnPos) ? centerTile : map.getTile(creaturePos);
            if (!creatureTile) {
                spdlog::warn("SpawnXmlReader: Creature '{}' references missing tile at {},{},{}",
                             name, creaturePos.x, creaturePos.y, creaturePos.z);
                continue;
            }

            if (auto* activeSpawn = centerTile->getSpawn()) {
                const int32_t offsetDist = std::max(
                    std::abs(creaturePos.x - spawnPos.x),
                    std::abs(creaturePos.y - spawnPos.y));
                if (offsetDist > 0) {
                    const int32_t neededRadius = std::min(offsetDist, Config::Spawn::MAX_RADIUS);
                    if (is_npc && (filter == SpawnKindFilter::NpcsOnly || std::string_view(spawnTag) == "npc")) {
                        activeSpawn->npc_radius = std::max(activeSpawn->npc_radius, neededRadius);
                        if (!activeSpawn->hasMonsters()) {
                            activeSpawn->radius = std::max(activeSpawn->radius, neededRadius);
                        }
                    } else {
                        activeSpawn->radius = std::max(activeSpawn->radius, neededRadius);
                        if (is_npc && activeSpawn->npc_radius > 0) {
                            activeSpawn->npc_radius = std::max(activeSpawn->npc_radius, neededRadius);
                        }
                    }
                }
            }

            const uint32_t weight = creatureNode.attribute("weight").as_uint(100);
            if (creatureTile->hasCreature()) {
                auto* existing = creatureTile->getCreature();
                if (existing && !existing->is_npc && !is_npc) {
                    existing->alternatives.push_back(
                        Domain::CreatureAlternative{name, weight});
                    result.creatures_loaded++;
                    continue;
                }
                spdlog::warn("SpawnXmlReader: Duplicate creature '{}' at {},{},{}",
                             name, creaturePos.x, creaturePos.y, creaturePos.z);
                continue;
            }

            auto creature = std::make_unique<Domain::Creature>(
                name, spawn_time, direction, is_npc);
            creature->weight = weight;
            creature->setPosition(creaturePos);
            creatureTile->setCreature(std::move(creature));

            result.creatures_loaded++;
        }
    }

    result.success = true;
    return result;
}

} // namespace IO
} // namespace MapEditor
