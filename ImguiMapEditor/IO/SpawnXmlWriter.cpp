#include "SpawnXmlWriter.h"
#include "Domain/Creature.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <cstdint>
#include <format>
#include <map>
#include <pugixml.hpp>
#include <set>
#include <spdlog/spdlog.h>
#include <string_view>
#include <system_error>

namespace MapEditor::IO {

namespace {

std::map<Domain::Position, const Domain::Spawn*> collectSpawnsByPosition(
    const Domain::ChunkedMap& map) {
    std::map<Domain::Position, const Domain::Spawn*> spawnMap;
    map.forEachChunk([&spawnMap](const Domain::Chunk* chunk, int16_t) {
        if (!chunk || !chunk->hasSpawns()) {
            return;
        }
        for (const Domain::Tile* tile : chunk->getSpawnTiles()) {
            if (!tile) {
                continue;
            }
            if (const Domain::Spawn* spawn = tile->getSpawn()) {
                spawnMap[tile->getPosition()] = spawn;
            }
        }
    });
    return spawnMap;
}

void appendCreatureXml(pugi::xml_node& spawnNode,
                       const char* tag,
                       const std::string& name,
                       int32_t dx,
                       int32_t dy,
                       int16_t z,
                       int32_t spawnTime,
                       int32_t direction,
                       uint32_t weight,
                       bool isSplitSpawns,
                       bool emitWeight) {
    pugi::xml_node node = spawnNode.append_child(tag);
    node.append_attribute("name") = name.c_str();
    node.append_attribute("x") = dx;
    node.append_attribute("y") = dy;
    if (isSplitSpawns) {
        node.append_attribute("z") = static_cast<int>(z);
    }
    node.append_attribute("spawntime") = std::max<int32_t>(1, spawnTime);
    node.append_attribute("direction") = direction;
    if (emitWeight) {
        node.append_attribute("weight") = weight;
    }
}

void appendCreatureAndAlternatives(pugi::xml_node& spawnNode,
                                   const Domain::Creature& creature,
                                   int32_t dx,
                                   int32_t dy,
                                   const Domain::Position& checkPos,
                                   bool isSplitSpawns,
                                   std::string_view pathUtf8,
                                   std::vector<std::string>* warningsOut) {
    const char* creatureTag = creature.is_npc ? "npc" : "monster";
    const bool emitWeight =
        isSplitSpawns && !creature.is_npc && creature.weight.has_value();
    appendCreatureXml(spawnNode, creatureTag, creature.name, dx, dy, checkPos.z,
                      creature.spawn_time, creature.direction,
                      creature.weight.value_or(0u),
                      isSplitSpawns, emitWeight);

    if (creature.alternatives.empty()) {
        return;
    }

    if (isSplitSpawns && !creature.is_npc) {
        for (const auto& alt : creature.alternatives) {
            appendCreatureXml(spawnNode, "monster", alt.name, dx, dy, checkPos.z,
                              alt.spawn_time, alt.direction,
                              alt.weight.value_or(0u),
                              true, alt.weight.has_value());
        }
    } else if (!isSplitSpawns) {
        const std::string warning = std::format(
            "Skipping {} split-spawn alternative(s) on creature '{}' at ({},{},{}) during unified <spawns> save to '{}'",
            creature.alternatives.size(), creature.name,
            checkPos.x, checkPos.y, checkPos.z, pathUtf8);
        spdlog::warn("[SpawnXmlWriter] {}", warning);
        if (warningsOut) {
            warningsOut->push_back(warning);
        }
    }
}

void writeSpawnArea(pugi::xml_node& rootNode,
                    const char* spawnTag,
                    const Domain::Position& pos,
                    const Domain::Spawn& spawn,
                    const Domain::ChunkedMap& map,
                    SpawnKindFilter filter,
                    std::string_view pathUtf8,
                    std::set<Domain::Position>& savedCreatures,
                    std::vector<std::string>* warningsOut) {
    const int32_t writeRadius =
        filter == SpawnKindFilter::NpcsOnly
            ? spawn.effectiveRadius(true)
            : (filter == SpawnKindFilter::MonstersOnly
                   ? spawn.effectiveRadius(false)
                   : std::max(spawn.radius, spawn.npc_radius));
    if (writeRadius < 1) {
        return;
    }

    const bool isSplitSpawns = (filter != SpawnKindFilter::All);
    pugi::xml_node spawnNode = rootNode.append_child(spawnTag);
    spawnNode.append_attribute("centerx") = pos.x;
    spawnNode.append_attribute("centery") = pos.y;
    spawnNode.append_attribute("centerz") = static_cast<int>(pos.z);
    spawnNode.append_attribute("radius") = writeRadius;

    bool sawOtherKind = false;

    for (int dx = -writeRadius; dx <= writeRadius; dx++) {
        for (int dy = -writeRadius; dy <= writeRadius; dy++) {
            const int32_t tx = pos.x + dx;
            const int32_t ty = pos.y + dy;
            if (tx < 0 || ty < 0) {
                continue;
            }
            const Domain::Position checkPos(tx, ty, pos.z);
            const Domain::Tile* tile = map.getTile(checkPos);
            const Domain::Creature* creature =
                (tile && tile->hasCreature()) ? tile->getCreature() : nullptr;
            if (!creature) {
                continue;
            }

            if (isSplitSpawns && creature->is_npc != (filter == SpawnKindFilter::NpcsOnly)) {
                sawOtherKind = true;
                continue;
            }
            if (savedCreatures.contains(checkPos)) {
                continue;
            }

            appendCreatureAndAlternatives(spawnNode, *creature, dx, dy, checkPos,
                                          isSplitSpawns, pathUtf8, warningsOut);
            savedCreatures.insert(checkPos);
        }
    }

    if (isSplitSpawns && !spawnNode.first_child() &&
        (sawOtherKind || filter == SpawnKindFilter::NpcsOnly)) {
        rootNode.remove_child(spawnNode);
    }
}

} // namespace

bool SpawnXmlWriter::write(const std::filesystem::path& path,
                           const Domain::ChunkedMap& map,
                           SpawnKindFilter filter,
                           std::string* error_out,
                           std::vector<std::string>* warnings_out) {
    if (path.empty()) {
        if (error_out) {
            *error_out = "Spawn XML output path is empty";
        }
        return false;
    }

    const std::string pathUtf8 = Utils::fromUtf8Path(path);
    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            if (error_out) {
                *error_out = "Failed to create directory '" + Utils::fromUtf8Path(parent) +
                             "': " + ec.message();
            }
            return false;
        }
    }

    pugi::xml_document doc;
    pugi::xml_node decl = doc.prepend_child(pugi::node_declaration);
    if (!decl) {
        if (error_out) {
            *error_out = "Failed to create XML declaration for '" + pathUtf8 + "'";
        }
        return false;
    }
    decl.append_attribute("version") = "1.0";
    decl.append_attribute("encoding") = "UTF-8";

    const char* rootTag = "spawns";
    const char* spawnTag = "spawn";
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
            *error_out = "Failed to create root node for '" + pathUtf8 + "'";
        }
        return false;
    }

    const auto spawnMap = collectSpawnsByPosition(map);
    std::set<Domain::Position> savedCreatures;
    for (const auto& [pos, spawn] : spawnMap) {
        if (spawn) {
            writeSpawnArea(rootNode, spawnTag, pos, *spawn, map, filter,
                           pathUtf8, savedCreatures, warnings_out);
        }
    }

    if (!doc.save_file(path.c_str(), "\t", pugi::format_default, pugi::encoding_utf8)) {
        if (error_out) {
            *error_out = "Failed to write spawns XML to '" + pathUtf8 + "'";
        }
        return false;
    }
    return true;
}

} // namespace MapEditor::IO
