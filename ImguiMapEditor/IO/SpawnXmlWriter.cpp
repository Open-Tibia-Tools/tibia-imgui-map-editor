#include "SpawnXmlWriter.h"
#include "Domain/Creature.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "IO/SidecarPathUtils.h"
#include <algorithm>
#include <map>
#include <pugixml.hpp>
#include <set>
#include <system_error>

namespace MapEditor::IO {

bool SpawnXmlWriter::write(const std::filesystem::path& path,
                           const Domain::ChunkedMap& map,
                           SpawnKindFilter filter,
                           std::string* error_out) {
    if (path.empty()) {
        if (error_out) {
            *error_out = "Spawn XML output path is empty";
        }
        return false;
    }

    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            if (error_out) {
                *error_out = "Failed to create directory '" + fromUtf8Path(parent) +
                             "': " + ec.message();
            }
            return false;
        }
    }

    pugi::xml_document doc;
    pugi::xml_node decl = doc.prepend_child(pugi::node_declaration);
    if (!decl) {
        if (error_out) {
            *error_out = "Failed to create XML declaration for '" + fromUtf8Path(path) + "'";
        }
        return false;
    }
    decl.append_attribute("version") = "1.0";
    decl.append_attribute("encoding") = "UTF-8";

    const char* rootTag = "spawns";
    const char* spawnTag = "spawn";
    const bool is_split_spawns = (filter != SpawnKindFilter::All);
    if (filter == SpawnKindFilter::MonstersOnly) {
        rootTag = "monsters";
        spawnTag = "monster";
    } else if (filter == SpawnKindFilter::NpcsOnly) {
        rootTag = "npcs";
        spawnTag = "npc";
    }

    pugi::xml_node rootNode = doc.append_child(rootTag);
    if (!rootNode) {
        if (error_out) {
            *error_out = "Failed to create root node for '" + fromUtf8Path(path) + "'";
        }
        return false;
    }

    std::map<Domain::Position, const Domain::Spawn*> spawn_map;
    map.forEachChunk([&spawn_map](const Domain::Chunk* chunk, int16_t) {
        if (!chunk || !chunk->hasSpawns()) {
            return;
        }
        for (const Domain::Tile* tile : chunk->getSpawnTiles()) {
            if (!tile) {
                continue;
            }
            if (const Domain::Spawn* spawn = tile->getSpawn()) {
                spawn_map[tile->getPosition()] = spawn;
            }
        }
    });

    std::set<Domain::Position> saved_creatures;

    for (const auto& [pos, spawn] : spawn_map) {
        if (!spawn) {
            continue;
        }
        if (filter == SpawnKindFilter::MonstersOnly && !spawn->hasMonsters()) {
            continue;
        }
        if (filter == SpawnKindFilter::NpcsOnly && !spawn->hasNpcs()) {
            continue;
        }

        const int32_t writeRadius =
            filter == SpawnKindFilter::NpcsOnly
                ? spawn->effectiveRadius(true)
                : (filter == SpawnKindFilter::MonstersOnly
                       ? spawn->radius
                       : std::max(spawn->radius, spawn->npc_radius));

        pugi::xml_node spawnNode = rootNode.append_child(spawnTag);
        spawnNode.append_attribute("centerx") = pos.x;
        spawnNode.append_attribute("centery") = pos.y;
        spawnNode.append_attribute("centerz") = static_cast<int>(pos.z);
        spawnNode.append_attribute("radius") = writeRadius;

        bool saw_other_kind = false;

        for (int dx = -writeRadius; dx <= writeRadius; dx++) {
            for (int dy = -writeRadius; dy <= writeRadius; dy++) {
                const int32_t tx = pos.x + dx;
                const int32_t ty = pos.y + dy;
                if (tx < 0 || ty < 0) {
                    continue;
                }
                const Domain::Position checkPos(tx, ty, pos.z);
                const Domain::Tile* tile = map.getTile(checkPos);
                if (!tile || !tile->hasCreature()) {
                    continue;
                }

                const Domain::Creature* creature = tile->getCreature();
                if (!creature) {
                    continue;
                }

                if (is_split_spawns && creature->is_npc != (filter == SpawnKindFilter::NpcsOnly)) {
                    saw_other_kind = true;
                    continue;
                }

                if (saved_creatures.contains(checkPos)) {
                    continue;
                }

                const char* creatureTag = creature->is_npc ? "npc" : "monster";
                const bool emitWeight =
                    is_split_spawns && !creature->is_npc &&
                    (creature->weight != 100u || !creature->alternatives.empty());
                pugi::xml_node creatureNode = spawnNode.append_child(creatureTag);
                creatureNode.append_attribute("name") = creature->name.c_str();
                creatureNode.append_attribute("x") = dx;
                creatureNode.append_attribute("y") = dy;
                if (is_split_spawns) {
                    creatureNode.append_attribute("z") = static_cast<int>(pos.z);
                }
                creatureNode.append_attribute("spawntime") =
                    std::max<int32_t>(1, creature->spawn_time);
                creatureNode.append_attribute("direction") = creature->direction;
                if (emitWeight) {
                    creatureNode.append_attribute("weight") = creature->weight;
                }

                if (is_split_spawns && !creature->is_npc) {
                    for (const auto& alt : creature->alternatives) {
                        pugi::xml_node altNode = spawnNode.append_child("monster");
                        altNode.append_attribute("name") = alt.name.c_str();
                        altNode.append_attribute("x") = dx;
                        altNode.append_attribute("y") = dy;
                        altNode.append_attribute("z") = static_cast<int>(pos.z);
                        altNode.append_attribute("spawntime") =
                            std::max<int32_t>(1, creature->spawn_time);
                        altNode.append_attribute("direction") = creature->direction;
                        altNode.append_attribute("weight") = alt.weight;
                    }
                }

                saved_creatures.insert(checkPos);
            }
        }

        if (is_split_spawns && !spawnNode.first_child() &&
            (saw_other_kind || filter == SpawnKindFilter::NpcsOnly)) {
            rootNode.remove_child(spawnNode);
        }
    }

    if (!doc.save_file(path.c_str(), "\t", pugi::format_default, pugi::encoding_utf8)) {
        if (error_out) {
            *error_out = "Failed to write spawns XML to '" + fromUtf8Path(path) + "'";
        }
        return false;
    }
    return true;
}

} // namespace MapEditor::IO
