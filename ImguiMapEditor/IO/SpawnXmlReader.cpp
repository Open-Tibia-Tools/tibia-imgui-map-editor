#include "SpawnXmlReader.h"
#include "Core/Config.h"
#include "Domain/Creature.h"
#include "IO/BrushXmlCommon.h"
#include "IO/XmlUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <optional>
#include <pugixml.hpp>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>

namespace MapEditor {
namespace IO {

namespace {

bool fitsInt32(int64_t v) noexcept {
    return v >= std::numeric_limits<int32_t>::min() &&
           v <= std::numeric_limits<int32_t>::max();
}

std::optional<int64_t> parseXmlInt64(const pugi::xml_attribute& attr) noexcept {
    if (!attr) {
        return std::nullopt;
    }
    return parseInteger<int64_t>(attr.value());
}

struct ParsedSpawnHeader {
    Domain::Position pos;
    int32_t radius = 1;
};

std::optional<ParsedSpawnHeader> parseSpawnHeader(const pugi::xml_node& spawnNode,
                                                  std::string_view pathUtf8) {
    const auto parsedCx = parseXmlInt64(spawnNode.attribute("centerx"));
    const auto parsedCy = parseXmlInt64(spawnNode.attribute("centery"));
    const auto parsedCz = parseXmlInt64(spawnNode.attribute("centerz"));
    if (!parsedCx || !parsedCy || !parsedCz ||
        !fitsInt32(*parsedCx) || !fitsInt32(*parsedCy) ||
        *parsedCx <= 0 || *parsedCy <= 0 || *parsedCz < 0 || *parsedCz > 15) {
        spdlog::warn("SpawnXmlReader: Invalid spawn center ('{}','{}','{}') in '{}', skipping",
                     spawnNode.attribute("centerx").value(),
                     spawnNode.attribute("centery").value(),
                     spawnNode.attribute("centerz").value(),
                     pathUtf8);
        return std::nullopt;
    }

    const int32_t centerX = static_cast<int32_t>(*parsedCx);
    const int32_t centerY = static_cast<int32_t>(*parsedCy);
    const int16_t centerZ = static_cast<int16_t>(*parsedCz);

    const auto parsedRadius = parseXmlInt64(spawnNode.attribute("radius"));
    if (!parsedRadius || *parsedRadius < 1) {
        spdlog::warn("SpawnXmlReader: Invalid spawn radius ('{}') at {},{},{} in '{}', skipping",
                     spawnNode.attribute("radius").value(), centerX, centerY, centerZ, pathUtf8);
        return std::nullopt;
    }

    int32_t radius = 1;
    if (*parsedRadius > Config::Spawn::MAX_RADIUS) {
        spdlog::warn("SpawnXmlReader: Clamping spawn radius ({}) to {} at {},{},{} in '{}'",
                     *parsedRadius, Config::Spawn::MAX_RADIUS, centerX, centerY, centerZ, pathUtf8);
        radius = Config::Spawn::MAX_RADIUS;
    } else {
        radius = static_cast<int32_t>(*parsedRadius);
    }

    return ParsedSpawnHeader{Domain::Position(centerX, centerY, centerZ), radius};
}

void ensureAndMergeSpawn(Domain::Tile& centerTile,
                         const Domain::Position& spawnPos,
                         int32_t radius,
                         Domain::SpawnKind incomingKind,
                         int& spawnsLoaded) {
    if (auto* existingSpawn = centerTile.getSpawn()) {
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
        return;
    }

    const int32_t npcRad =
        Domain::hasFlag(incomingKind, Domain::SpawnKind::Npc) ? radius : 0;
    centerTile.setSpawn(
        std::make_unique<Domain::Spawn>(spawnPos, radius, incomingKind, npcRad));
    spawnsLoaded++;
}

struct ParsedCreatureEntry {
    std::string name;
    Domain::Position pos;
    int32_t spawn_time = Config::Spawn::DEFAULT_SPAWN_TIME;
    int32_t direction = 2;
    uint32_t weight = 0u;
    bool is_npc = false;
};

int32_t parseCreatureSpawnTime(const pugi::xml_node& creatureNode,
                               std::string_view name,
                               const Domain::Position& spawnPos) {
    if (const auto stAttr = creatureNode.attribute("spawntime")) {
        const auto parsedSt = parseXmlInt64(stAttr);
        if (parsedSt && *parsedSt >= 1 &&
            *parsedSt <= std::numeric_limits<int32_t>::max()) {
            return static_cast<int32_t>(*parsedSt);
        }
        spdlog::warn("SpawnXmlReader: Creature '{}' has invalid spawntime ('{}') at spawn {},{},{} - defaulting to {}",
                     name, stAttr.value(), spawnPos.x, spawnPos.y, spawnPos.z,
                     Config::Spawn::DEFAULT_SPAWN_TIME);
    } else {
        spdlog::warn("SpawnXmlReader: Creature '{}' missing spawntime at spawn {},{},{} - defaulting to {}",
                     name, spawnPos.x, spawnPos.y, spawnPos.z,
                     Config::Spawn::DEFAULT_SPAWN_TIME);
    }
    return Config::Spawn::DEFAULT_SPAWN_TIME;
}

int32_t parseCreatureDirection(const pugi::xml_node& creatureNode,
                               std::string_view name,
                               const Domain::Position& spawnPos) {
    if (const auto dirAttr = creatureNode.attribute("direction")) {
        const auto parsedDir = parseXmlInt64(dirAttr);
        if (parsedDir && *parsedDir >= 0 && *parsedDir <= 3) {
            return static_cast<int32_t>(*parsedDir);
        }
        spdlog::warn("SpawnXmlReader: Creature '{}' has invalid direction ('{}') at spawn {},{},{} - defaulting to South (2)",
                     name, dirAttr.value(), spawnPos.x, spawnPos.y, spawnPos.z);
    }
    return 2;
}

uint32_t parseCreatureWeight(const pugi::xml_node& creatureNode,
                             std::string_view name,
                             const Domain::Position& creaturePos) {
    if (const auto weightAttr = creatureNode.attribute("weight")) {
        const auto parsedWeight = parseXmlInt64(weightAttr);
        if (parsedWeight && *parsedWeight >= 0 &&
            *parsedWeight <= static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) {
            return static_cast<uint32_t>(*parsedWeight);
        }
        spdlog::warn("SpawnXmlReader: Creature '{}' has invalid weight ('{}') at {},{},{} - defaulting to 0",
                     name, weightAttr.value(), creaturePos.x, creaturePos.y, creaturePos.z);
    }
    return 0u;
}

std::optional<ParsedCreatureEntry> parseCreatureEntry(const pugi::xml_node& creatureNode,
                                                      const Domain::Position& spawnPos,
                                                      SpawnKindFilter filter) {
    const std::string tagName = Utils::toLowerAscii(creatureNode.name());
    if (tagName != "monster" && tagName != "npc") {
        return std::nullopt;
    }

    const bool isNpc = (tagName == "npc");
    if ((filter == SpawnKindFilter::MonstersOnly && isNpc) ||
        (filter == SpawnKindFilter::NpcsOnly && !isNpc)) {
        return std::nullopt;
    }

    std::string name = creatureNode.attribute("name").as_string();
    if (name.empty()) {
        spdlog::warn("SpawnXmlReader: Creature missing name at spawn {},{},{}",
                     spawnPos.x, spawnPos.y, spawnPos.z);
        return std::nullopt;
    }

    const auto xAttr = creatureNode.attribute("x");
    const auto yAttr = creatureNode.attribute("y");
    const auto parsedOx = parseXmlInt64(xAttr);
    const auto parsedOy = parseXmlInt64(yAttr);
    if (!parsedOx || !parsedOy) {
        spdlog::warn("SpawnXmlReader: Creature '{}' missing or malformed x/y offset ('{}','{}') at spawn {},{},{}",
                     name, xAttr ? xAttr.value() : "", yAttr ? yAttr.value() : "",
                     spawnPos.x, spawnPos.y, spawnPos.z);
        return std::nullopt;
    }

    const int32_t spawnTime = parseCreatureSpawnTime(creatureNode, name, spawnPos);
    const int32_t direction = parseCreatureDirection(creatureNode, name, spawnPos);

    const int64_t cx = static_cast<int64_t>(spawnPos.x) + *parsedOx;
    const int64_t cy = static_cast<int64_t>(spawnPos.y) + *parsedOy;
    int64_t cz = spawnPos.z;
    if (const auto zAttr = creatureNode.attribute("z")) {
        const auto parsedZ = parseXmlInt64(zAttr);
        if (!parsedZ) {
            spdlog::warn("SpawnXmlReader: Creature '{}' has malformed z ('{}') at spawn {},{},{}",
                         name, zAttr.value(), spawnPos.x, spawnPos.y, spawnPos.z);
            return std::nullopt;
        }
        cz = *parsedZ;
    }

    if (!fitsInt32(cx) || !fitsInt32(cy) || cx <= 0 || cy <= 0 || cz < 0 || cz > 15) {
        spdlog::warn("SpawnXmlReader: Creature '{}' has invalid position ({},{},{})",
                     name, cx, cy, cz);
        return std::nullopt;
    }

    const Domain::Position creaturePos(
        static_cast<int32_t>(cx), static_cast<int32_t>(cy), static_cast<int16_t>(cz));
    const uint32_t weight = parseCreatureWeight(creatureNode, name, creaturePos);

    return ParsedCreatureEntry{
        .name = std::move(name),
        .pos = creaturePos,
        .spawn_time = spawnTime,
        .direction = direction,
        .weight = weight,
        .is_npc = isNpc,
    };
}

void expandSpawnRadiusForCreature(Domain::Spawn& activeSpawn,
                                  const Domain::Position& spawnPos,
                                  const Domain::Position& creaturePos,
                                  bool isNpc,
                                  bool npcSplitContext) {
    const int32_t offsetDist = std::max(
        std::abs(creaturePos.x - spawnPos.x),
        std::abs(creaturePos.y - spawnPos.y));
    if (offsetDist <= 0) {
        return;
    }
    const int32_t neededRadius = std::min(offsetDist, Config::Spawn::MAX_RADIUS);
    if (isNpc && npcSplitContext) {
        activeSpawn.npc_radius = std::max(activeSpawn.npc_radius, neededRadius);
        if (!activeSpawn.hasMonsters()) {
            activeSpawn.radius = std::max(activeSpawn.radius, neededRadius);
        }
    } else {
        activeSpawn.radius = std::max(activeSpawn.radius, neededRadius);
        if (isNpc && activeSpawn.npc_radius > 0) {
            activeSpawn.npc_radius = std::max(activeSpawn.npc_radius, neededRadius);
        }
    }
}

void applyCreatureToMap(const ParsedCreatureEntry& entry,
                        Domain::ChunkedMap& map,
                        Domain::Tile& centerTile,
                        const Domain::Position& spawnPos,
                        bool npcSplitContext,
                        int& creaturesLoaded) {
    auto* creatureTile = (entry.pos == spawnPos) ? &centerTile : map.getTile(entry.pos);
    if (!creatureTile) {
        spdlog::warn("SpawnXmlReader: Creature '{}' references missing tile at {},{},{}",
                     entry.name, entry.pos.x, entry.pos.y, entry.pos.z);
        return;
    }

    if (auto* activeSpawn = centerTile.getSpawn()) {
        expandSpawnRadiusForCreature(*activeSpawn, spawnPos, entry.pos, entry.is_npc, npcSplitContext);
    }

    if (creatureTile->hasCreature()) {
        auto* existing = creatureTile->getCreature();
        if (existing && !existing->is_npc && !entry.is_npc) {
            existing->alternatives.push_back(
                Domain::CreatureAlternative{entry.name, entry.weight, entry.spawn_time, entry.direction});
            creaturesLoaded++;
            return;
        }
        spdlog::warn("SpawnXmlReader: Duplicate creature '{}' at {},{},{}",
                     entry.name, entry.pos.x, entry.pos.y, entry.pos.z);
        return;
    }

    auto creature = std::make_unique<Domain::Creature>(
        entry.name, entry.spawn_time, entry.direction, entry.is_npc);
    creature->weight = entry.weight;
    creature->setPosition(entry.pos);
    creatureTile->setCreature(std::move(creature));
    creaturesLoaded++;
}

} // namespace

SpawnXmlReader::Result SpawnXmlReader::read(const std::filesystem::path& path,
                                            Domain::ChunkedMap& map,
                                            SpawnKindFilter filter) {
    Result result;
    const std::string pathUtf8 = Utils::fromUtf8Path(path);

    pugi::xml_document doc;
    pugi::xml_node root = XmlUtils::loadXmlDocument(
        path, {"spawns", "monsters", "npcs"}, doc, result.error);
    if (!root) {
        return result;
    }

    const std::string_view rootName = root.name();
    const char* spawnTag = (rootName == "monsters")
                               ? "monster"
                               : ((rootName == "npcs") ? "npc" : "spawn");
    const Domain::SpawnKind incomingKind =
        (filter == SpawnKindFilter::MonstersOnly || std::string_view(spawnTag) == "monster")
            ? Domain::SpawnKind::Monster
            : ((filter == SpawnKindFilter::NpcsOnly || std::string_view(spawnTag) == "npc")
                   ? Domain::SpawnKind::Npc
                   : (Domain::SpawnKind::Monster | Domain::SpawnKind::Npc));
    const bool npcSplitContext =
        (filter == SpawnKindFilter::NpcsOnly || std::string_view(spawnTag) == "npc");

    for (pugi::xml_node spawnNode : root.children(spawnTag)) {
        const auto header = parseSpawnHeader(spawnNode, pathUtf8);
        if (!header) {
            continue;
        }

        auto* centerTile = map.getTile(header->pos);
        if (!centerTile) {
            centerTile = map.getOrCreateTile(header->pos);
        }
        if (!centerTile) {
            spdlog::warn("SpawnXmlReader: Could not access tile for spawn at {},{},{}",
                         header->pos.x, header->pos.y, header->pos.z);
            continue;
        }

        ensureAndMergeSpawn(*centerTile, header->pos, header->radius,
                            incomingKind, result.spawns_loaded);

        for (pugi::xml_node creatureNode : spawnNode.children()) {
            const auto entry = parseCreatureEntry(creatureNode, header->pos, filter);
            if (!entry) {
                continue;
            }
            applyCreatureToMap(*entry, map, *centerTile, header->pos,
                               npcSplitContext, result.creatures_loaded);
        }
    }

    result.success = true;
    return result;
}

} // namespace IO
} // namespace MapEditor
