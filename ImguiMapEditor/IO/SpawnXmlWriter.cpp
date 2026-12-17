#include "SpawnXmlWriter.h"
#include "Domain/Creature.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include <map>
#include <pugixml.hpp>
#include <set>
#include <system_error>

namespace MapEditor::IO {

bool SpawnXmlWriter::write(const std::filesystem::path& path,
                           const Domain::ChunkedMap& map,
                           SpawnKindFilter filter) {
    std::error_code ec;
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }

    pugi::xml_document doc;
    pugi::xml_node decl = doc.prepend_child(pugi::node_declaration);
    if (!decl) {
        return false;
    }
    decl.append_attribute("version") = "1.0";
    decl.append_attribute("encoding") = "UTF-8";

    const char* rootTag = "spawns";
    const char* spawnTag = "spawn";
    const bool is_otbm5 = (filter != SpawnKindFilter::All);
    if (filter == SpawnKindFilter::MonstersOnly) {
        rootTag = "monsters";
        spawnTag = "monster";
    } else if (filter == SpawnKindFilter::NpcsOnly) {
        rootTag = "npcs";
        spawnTag = "npc";
    }

    pugi::xml_node rootNode = doc.append_child(rootTag);

    std::map<Domain::Position, const Domain::Spawn*> spawn_map;
    map.forEachTile([&spawn_map](const Domain::Tile* tile) {
        if (!tile || !tile->hasSpawn()) {
            return;
        }
        if (const Domain::Spawn* spawn = tile->getSpawn()) {
            spawn_map[spawn->position] = spawn;
        }
    });

    std::set<Domain::Position> saved_creatures;

    for (const auto& [pos, spawn] : spawn_map) {
        if (!spawn) {
            continue;
        }

        pugi::xml_node spawnNode = rootNode.append_child(spawnTag);
        spawnNode.append_attribute("centerx") = pos.x;
        spawnNode.append_attribute("centery") = pos.y;
        spawnNode.append_attribute("centerz") = static_cast<int>(pos.z);
        spawnNode.append_attribute("radius") = spawn->radius;

        bool saw_other_kind = false;

        for (int dx = -spawn->radius; dx <= spawn->radius; dx++) {
            for (int dy = -spawn->radius; dy <= spawn->radius; dy++) {
                const Domain::Position checkPos(pos.x + dx, pos.y + dy, pos.z);
                const Domain::Tile* tile = map.getTile(checkPos);
                if (!tile || !tile->hasCreature()) {
                    continue;
                }

                const Domain::Creature* creature = tile->getCreature();
                if (!creature) {
                    continue;
                }

                if (is_otbm5 && creature->is_npc != (filter == SpawnKindFilter::NpcsOnly)) {
                    saw_other_kind = true;
                    continue;
                }

                if (saved_creatures.contains(checkPos)) {
                    continue;
                }

                const char* creatureTag = creature->is_npc ? "npc" : "monster";
                pugi::xml_node creatureNode = spawnNode.append_child(creatureTag);
                creatureNode.append_attribute("name") = creature->name.c_str();
                creatureNode.append_attribute("x") = dx;
                creatureNode.append_attribute("y") = dy;
                if (is_otbm5) {
                    creatureNode.append_attribute("z") = static_cast<int>(pos.z);
                }
                creatureNode.append_attribute("spawntime") = creature->spawn_time;
                creatureNode.append_attribute("direction") = creature->direction;

                saved_creatures.insert(checkPos);
            }
        }

        if (is_otbm5 && !spawnNode.first_child() &&
            (saw_other_kind || filter == SpawnKindFilter::NpcsOnly)) {
            rootNode.remove_child(spawnNode);
        }
    }

    return doc.save_file(path.c_str(), "\t", pugi::format_default,
                         pugi::encoding_utf8);
}

} // namespace MapEditor::IO
