#include "SpawnXmlReader.h"
#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/Creature.h"
#include "IO/BrushXmlCommon.h"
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
#include <system_error>
#include <utility>

namespace MapEditor {
namespace IO {

namespace {

enum class RootFormat : uint8_t {
    Spawns,
    Monsters,
    Npcs
};

struct MatchedRoot {
    pugi::xml_node node;
    RootFormat format = RootFormat::Spawns;
    const char* spawn_tag = "spawn";
};

struct ParsedSpawnHeader {
    Domain::Position pos;
    int32_t radius = 1;
};

[[nodiscard]] bool fitsInt32(int64_t v) noexcept {
    return v >= std::numeric_limits<int32_t>::min() &&
           v <= std::numeric_limits<int32_t>::max();
}

[[nodiscard]] std::optional<int64_t> parseXmlInt64(const pugi::xml_attribute& attr) noexcept {
    if (!attr) {
        return std::nullopt;
    }
    return parseInteger<int64_t>(attr.value());
}

[[nodiscard]] std::optional<MatchedRoot> findSpawnRoot(const pugi::xml_document& doc) noexcept {
    for (const pugi::xml_node child : doc.children()) {
        if (child.type() != pugi::node_element) {
            continue;
        }
        const std::string_view name = child.name();
        if (Utils::equalsIgnoreCaseAscii(name, "spawns")) {
            return MatchedRoot{child, RootFormat::Spawns, "spawn"};
        }
        if (Utils::equalsIgnoreCaseAscii(name, "monsters")) {
            return MatchedRoot{child, RootFormat::Monsters, "monster"};
        }
        if (Utils::equalsIgnoreCaseAscii(name, "npcs")) {
            return MatchedRoot{child, RootFormat::Npcs, "npc"};
        }
    }
    return std::nullopt;
}

[[nodiscard]] bool hasElementChild(const pugi::xml_node& node) noexcept {
    for (const pugi::xml_node child : node.children()) {
        if (child.type() == pugi::node_element) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] std::optional<ParsedSpawnHeader> parseSpawnHeader(const pugi::xml_node& spawnNode,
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

    const auto radiusAttr = spawnNode.attribute("radius");
    const bool hasChildren = hasElementChild(spawnNode);
    int32_t radius = 1;
    if (!radiusAttr) {
        if (!hasChildren) {
            spdlog::warn("SpawnXmlReader: Missing spawn radius on empty spawn at {},{},{} in '{}', skipping",
                         centerX, centerY, centerZ, pathUtf8);
            return std::nullopt;
        }
        spdlog::warn("SpawnXmlReader: Missing spawn radius at {},{},{} in '{}' - clamping to 1",
                     centerX, centerY, centerZ, pathUtf8);
        radius = 1;
    } else {
        const auto parsedRadius = parseXmlInt64(radiusAttr);
        if (!parsedRadius || *parsedRadius < 0) {
            spdlog::warn("SpawnXmlReader: Invalid spawn radius ('{}') at {},{},{} in '{}', skipping",
                         radiusAttr.value(), centerX, centerY, centerZ, pathUtf8);
            return std::nullopt;
        }
        if (*parsedRadius == 0) {
            if (!hasChildren) {
                spdlog::warn("SpawnXmlReader: Zero spawn radius on empty spawn at {},{},{} in '{}', skipping",
                             centerX, centerY, centerZ, pathUtf8);
                return std::nullopt;
            }
            spdlog::warn("SpawnXmlReader: Clamping spawn radius (0) to 1 at {},{},{} in '{}'",
                         centerX, centerY, centerZ, pathUtf8);
            radius = 1;
        } else if (*parsedRadius > Config::Spawn::MAX_RADIUS) {
            spdlog::warn("SpawnXmlReader: Clamping spawn radius ({}) to {} at {},{},{} in '{}'",
                         *parsedRadius, Config::Spawn::MAX_RADIUS, centerX, centerY, centerZ, pathUtf8);
            radius = Config::Spawn::MAX_RADIUS;
        } else {
            radius = static_cast<int32_t>(*parsedRadius);
        }
    }

    return ParsedSpawnHeader{Domain::Position(centerX, centerY, centerZ), radius};
}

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

std::optional<uint32_t> parseCreatureWeight(const pugi::xml_node& creatureNode,
                                            std::string_view name,
                                            const Domain::Position& creaturePos) {
    if (const auto weightAttr = creatureNode.attribute("weight")) {
        const auto parsedWeight = parseXmlInt64(weightAttr);
        if (parsedWeight && *parsedWeight >= 0 &&
            *parsedWeight <= static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) {
            return static_cast<uint32_t>(*parsedWeight);
        }
        spdlog::warn("SpawnXmlReader: Creature '{}' has invalid weight ('{}') at {},{},{} - omitting weight",
                     name, weightAttr.value(), creaturePos.x, creaturePos.y, creaturePos.z);
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<ParsedCreatureEntry> parseCreatureEntry(const pugi::xml_node& creatureNode,
                                                                    const Domain::Position& spawnPos,
                                                                    SpawnKindFilter filter) {
    const std::string_view tagName = creatureNode.name();
    const bool isMonster = Utils::equalsIgnoreCaseAscii(tagName, "monster");
    const bool isNpc = Utils::equalsIgnoreCaseAscii(tagName, "npc");
    if (!isMonster && !isNpc) {
        return std::nullopt;
    }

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
    const std::optional<uint32_t> weight =
        parseCreatureWeight(creatureNode, name, creaturePos);

    return ParsedCreatureEntry{
        .name = std::move(name),
        .pos = creaturePos,
        .spawn_time = spawnTime,
        .direction = direction,
        .weight = weight,
        .is_npc = isNpc,
    };
}

void invalidateSpawnTile(Domain::Tile& centerTile) {
    if (auto* chunk = centerTile.getParentChunk()) {
        chunk->invalidateSpawns();
    }
    centerTile.markDirty();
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
        if (SpawnXmlReader::expandSpawnRadiusForCreature(
                *activeSpawn, spawnPos, entry.pos, entry.is_npc, npcSplitContext)) {
            invalidateSpawnTile(centerTile);
        }
    }

    if (creatureTile->hasCreature()) {
        auto* existing = creatureTile->getCreature();
        if (existing && !existing->is_npc && !entry.is_npc) {
            const Domain::CreatureAlternative candidate{
                entry.name, entry.weight, entry.spawn_time, entry.direction};
            if (SpawnXmlReader::appendUniqueCreatureAlternative(*existing, candidate)) {
                creatureTile->markDirty();
                creaturesLoaded++;
            } else {
                spdlog::warn("SpawnXmlReader: Duplicate creature alternative '{}' at {},{},{}",
                             entry.name, entry.pos.x, entry.pos.y, entry.pos.z);
            }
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

Domain::Spawn SpawnXmlReader::makeSpawn(const Domain::Position& pos,
                                        int32_t radius,
                                        Domain::SpawnKind kind) noexcept {
    const int32_t npcRadius =
        Domain::hasFlag(kind, Domain::SpawnKind::Npc) ? radius : 0;
    return Domain::Spawn(pos, radius, kind, npcRadius);
}

bool SpawnXmlReader::mergeSpawnData(Domain::Spawn& existing,
                                    const Domain::Spawn& incoming) noexcept {
    const Domain::SpawnKind prevKinds = existing.kinds;
    const int32_t prevRadius = existing.radius;
    const int32_t prevNpcRadius = existing.npc_radius;

    const bool hadMonsters = existing.hasMonsters();
    const bool hadNpcs = existing.hasNpcs();

    existing.kinds |= incoming.kinds;
    if (incoming.hasNpcs()) {
        const int32_t incomingNpcRadius = incoming.effectiveRadius(true);
        existing.npc_radius =
            hadNpcs ? std::max(existing.npc_radius, incomingNpcRadius)
                    : incomingNpcRadius;
    }
    if (incoming.hasMonsters()) {
        const int32_t incomingMonsterRadius = incoming.effectiveRadius(false);
        existing.radius =
            hadMonsters ? std::max(existing.radius, incomingMonsterRadius)
                        : incomingMonsterRadius;
    } else if (!hadMonsters) {
        existing.radius =
            existing.npc_radius > 0
                ? existing.npc_radius
                : std::max(existing.radius, incoming.radius);
    } else if (existing.radius == 0) {
        existing.radius = incoming.radius;
    }

    return existing.kinds != prevKinds || existing.radius != prevRadius ||
           existing.npc_radius != prevNpcRadius;
}

bool SpawnXmlReader::expandSpawnRadiusForCreature(Domain::Spawn& activeSpawn,
                                                  const Domain::Position& spawnPos,
                                                  const Domain::Position& creaturePos,
                                                  bool isNpc,
                                                  bool npcSplitContext) noexcept {
    const int32_t offsetDist = std::max(
        std::abs(creaturePos.x - spawnPos.x),
        std::abs(creaturePos.y - spawnPos.y));
    if (offsetDist <= 0) {
        return false;
    }
    const int32_t prevRadius = activeSpawn.radius;
    const int32_t prevNpcRadius = activeSpawn.npc_radius;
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
    return activeSpawn.radius != prevRadius ||
           activeSpawn.npc_radius != prevNpcRadius;
}

bool SpawnXmlReader::hasCreatureVariant(
    const Domain::Creature& existing,
    const Domain::CreatureAlternative& candidate) noexcept {
    if (existing.name == candidate.name &&
        existing.weight == candidate.weight &&
        existing.spawn_time == candidate.spawn_time &&
        existing.direction == candidate.direction) {
        return true;
    }
    return std::ranges::find(existing.alternatives, candidate) !=
           existing.alternatives.end();
}

bool SpawnXmlReader::appendUniqueCreatureAlternative(
    Domain::Creature& target,
    const Domain::CreatureAlternative& candidate) {
    if (hasCreatureVariant(target, candidate)) {
        return false;
    }
    target.alternatives.push_back(candidate);
    return true;
}

ParsedSpawnFile SpawnXmlReader::parseFile(const std::filesystem::path& path,
                                          SpawnKindFilter filter) {
    ParsedSpawnFile out;
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) {
        out.error = ec ? ("Failed to access file '" + Utils::toGenericUtf8Path(path) +
                          "': " + ec.message())
                       : ("File not found: " + Utils::toGenericUtf8Path(path));
        return out;
    }

    pugi::xml_document doc;
    const pugi::xml_parse_result parseResult = doc.load_file(path.c_str());
    if (!parseResult) {
        out.error = "XML parse error at offset " +
                    std::to_string(parseResult.offset) + ": " +
                    parseResult.description();
        return out;
    }

    const auto matchedRoot = findSpawnRoot(doc);
    if (!matchedRoot) {
        out.error = "Invalid root node: expected <spawns>, <monsters>, <npcs>";
        return out;
    }

    out.incoming_kind =
        (filter == SpawnKindFilter::MonstersOnly ||
         matchedRoot->format == RootFormat::Monsters)
            ? Domain::SpawnKind::Monster
            : ((filter == SpawnKindFilter::NpcsOnly ||
                matchedRoot->format == RootFormat::Npcs)
                   ? Domain::SpawnKind::Npc
                   : (Domain::SpawnKind::Monster | Domain::SpawnKind::Npc));
    out.npc_split_context = (filter == SpawnKindFilter::NpcsOnly ||
                             matchedRoot->format == RootFormat::Npcs);

    const std::string pathUtf8 = Utils::fromUtf8Path(path);
    for (const pugi::xml_node spawnNode : matchedRoot->node.children()) {
        if (spawnNode.type() != pugi::node_element) {
            continue;
        }
        const std::string_view childTag = spawnNode.name();
        const bool matchesExpected =
            Utils::equalsIgnoreCaseAscii(childTag, matchedRoot->spawn_tag);
        const bool isHybridSpawnTag =
            !matchesExpected && matchedRoot->format != RootFormat::Spawns &&
            Utils::equalsIgnoreCaseAscii(childTag, "spawn");
        if (!matchesExpected && !isHybridSpawnTag) {
            continue;
        }
        if (isHybridSpawnTag) {
            spdlog::debug("SpawnXmlReader: Accepting hybrid <{}> spawn container inside <{}> in '{}'",
                          childTag, matchedRoot->node.name(), pathUtf8);
        }
        const auto header = parseSpawnHeader(spawnNode, pathUtf8);
        if (!header) {
            continue;
        }

        ParsedSpawnEntry spawnEntry;
        spawnEntry.center = header->pos;
        spawnEntry.radius = header->radius;
        spawnEntry.kind = out.incoming_kind;

        for (const pugi::xml_node creatureNode : spawnNode.children()) {
            if (creatureNode.type() != pugi::node_element) {
                continue;
            }
            if (auto entry = parseCreatureEntry(creatureNode, header->pos, filter)) {
                spawnEntry.creatures.push_back(std::move(*entry));
            }
        }

        out.spawns.push_back(std::move(spawnEntry));
    }

    out.success = true;
    return out;
}

SpawnXmlReader::Result SpawnXmlReader::read(const std::filesystem::path& path,
                                            Domain::ChunkedMap& map,
                                            SpawnKindFilter filter) {
    Result result;
    const ParsedSpawnFile parsed = parseFile(path, filter);
    if (!parsed.success) {
        result.error = parsed.error;
        return result;
    }

    for (const auto& spawnEntry : parsed.spawns) {
        auto* centerTile = map.getTile(spawnEntry.center);
        if (!centerTile) {
            centerTile = map.getOrCreateTile(spawnEntry.center);
        }
        if (!centerTile) {
            spdlog::warn("SpawnXmlReader: Could not access tile for spawn at {},{},{}",
                         spawnEntry.center.x, spawnEntry.center.y, spawnEntry.center.z);
            continue;
        }

        const Domain::Spawn incoming =
            makeSpawn(spawnEntry.center, spawnEntry.radius, spawnEntry.kind);
        if (auto* existingSpawn = centerTile->getSpawn()) {
            if (mergeSpawnData(*existingSpawn, incoming)) {
                invalidateSpawnTile(*centerTile);
            }
        } else {
            centerTile->setSpawn(std::make_unique<Domain::Spawn>(incoming));
            result.spawns_loaded++;
        }

        for (const auto& creatureEntry : spawnEntry.creatures) {
            applyCreatureToMap(creatureEntry, map, *centerTile, spawnEntry.center,
                               parsed.npc_split_context, result.creatures_loaded);
        }
    }

    result.success = true;
    return result;
}

} // namespace IO
} // namespace MapEditor
