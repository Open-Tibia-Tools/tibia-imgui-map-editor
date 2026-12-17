#include "SpawnXmlReader.h"
#include "Domain/Creature.h"
#include <pugixml.hpp>
#include <spdlog/spdlog.h>
#include <algorithm>
#include <string_view>

namespace MapEditor {
namespace IO {

SpawnXmlReader::Result SpawnXmlReader::read(const std::filesystem::path& path,
                                            Domain::ChunkedMap& map,
                                            SpawnKindFilter filter) {
    Result result;

    if (!std::filesystem::exists(path)) {
        result.error = "File not found: " + path.string();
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
        Domain::Position spawnPos;
        spawnPos.x = spawnNode.attribute("centerx").as_int();
        spawnPos.y = spawnNode.attribute("centery").as_int();
        spawnPos.z = spawnNode.attribute("centerz").as_int();

        int radius = spawnNode.attribute("radius").as_int();
        if (radius < 1) {
            radius = 5;
        }

        auto* centerTile = map.getOrCreateTile(spawnPos);
        if (!centerTile) {
            spdlog::warn("Could not create tile for spawn at {},{},{}",
                         spawnPos.x, spawnPos.y, spawnPos.z);
            continue;
        }

        if (auto* existingSpawn = centerTile->getSpawn()) {
            existingSpawn->radius = std::max(existingSpawn->radius, radius);
        } else {
            centerTile->setSpawn(std::make_unique<Domain::Spawn>(spawnPos, radius));
            result.spawns_loaded++;
        }

        for (pugi::xml_node creatureNode : spawnNode.children()) {
            const std::string_view tagName = creatureNode.name();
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

            std::string name = creatureNode.attribute("name").as_string();
            int spawn_time = creatureNode.attribute("spawntime").as_int();
            int offset_x = creatureNode.attribute("x").as_int();
            int offset_y = creatureNode.attribute("y").as_int();
            int creature_z = creatureNode.attribute("z").as_int(spawnPos.z);
            int direction = creatureNode.attribute("direction").as_int(2);

            Domain::Position creaturePos;
            creaturePos.x = spawnPos.x + offset_x;
            creaturePos.y = spawnPos.y + offset_y;
            creaturePos.z = static_cast<int16_t>(creature_z);

            auto* creatureTile = map.getOrCreateTile(creaturePos);
            if (!creatureTile) {
                spdlog::warn("Could not create tile for creature {} at {},{},{}",
                             name, creaturePos.x, creaturePos.y, creaturePos.z);
                continue;
            }

            if (creatureTile->hasCreature()) {
                continue;
            }

            auto creature = std::make_unique<Domain::Creature>(
                name, spawn_time, direction, is_npc);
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
