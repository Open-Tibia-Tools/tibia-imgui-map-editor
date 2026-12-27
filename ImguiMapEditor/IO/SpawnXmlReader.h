#pragma once
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Position.h"
#include "Domain/Spawn.h"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor {
namespace IO {

enum class SpawnKindFilter : uint8_t {
    All = 0,
    MonstersOnly = 1,
    NpcsOnly = 2
};

struct ParsedCreatureEntry {
    std::string name;
    Domain::Position pos;
    int32_t spawn_time = Config::Spawn::DEFAULT_SPAWN_TIME;
    int32_t direction = 2;
    std::optional<uint32_t> weight;
    bool is_npc = false;
};

struct ParsedSpawnEntry {
    Domain::Position center;
    int32_t radius = 1;
    Domain::SpawnKind kind = Domain::SpawnKind::Monster | Domain::SpawnKind::Npc;
    std::vector<ParsedCreatureEntry> creatures;
};

struct ParsedSpawnFile {
    bool success = false;
    std::string error;
    Domain::SpawnKind incoming_kind =
        Domain::SpawnKind::Monster | Domain::SpawnKind::Npc;
    bool npc_split_context = false;
    std::vector<ParsedSpawnEntry> spawns;
};

class SpawnXmlReader {
public:
    struct Result {
        bool success = false;
        std::string error;
        int spawns_loaded = 0;
        int creatures_loaded = 0;
    };

    /**
     * Pure, non-mutating parse of a spawns XML file.
     * Supports case-insensitive <spawns>/<spawn>, <monsters>/<monster>,
     * and <npcs>/<npc> schemas without mutating any ChunkedMap.
     */
    [[nodiscard]] static ParsedSpawnFile
    parseFile(const std::filesystem::path& path,
              SpawnKindFilter filter = SpawnKindFilter::All);

    /**
     * Construct a Domain::Spawn from parsed spawn header values.
     */
    [[nodiscard]] static Domain::Spawn
    makeSpawn(const Domain::Position& pos,
              int32_t radius,
              Domain::SpawnKind kind) noexcept;

    /**
     * Merge incoming spawn kinds and per-kind radii into existing.
     * Returns true iff any field of existing changed.
     */
    [[nodiscard]] static bool
    mergeSpawnData(Domain::Spawn& existing,
                   const Domain::Spawn& incoming) noexcept;

    /**
     * Expand activeSpawn radius (clamped to Config::Spawn::MAX_RADIUS) to
     * cover a creature at creaturePos relative to spawnPos.
     * Returns true iff radius or npc_radius actually grew.
     */
    [[nodiscard]] static bool
    expandSpawnRadiusForCreature(Domain::Spawn& activeSpawn,
                                 const Domain::Position& spawnPos,
                                 const Domain::Position& creaturePos,
                                 bool isNpc,
                                 bool npcSplitContext) noexcept;

    /**
     * Returns true iff existing already matches candidate on its primary
     * variant or in existing.alternatives (name, weight, spawn_time, direction).
     */
    [[nodiscard]] static bool
    hasCreatureVariant(const Domain::Creature& existing,
                       const Domain::CreatureAlternative& candidate) noexcept;

    /**
     * Appends candidate to target.alternatives iff no identical
     * (name, weight, spawn_time, direction) variant already exists on target.
     * Returns true iff candidate was appended.
     */
    [[nodiscard]] static bool
    appendUniqueCreatureAlternative(Domain::Creature& target,
                                    const Domain::CreatureAlternative& candidate);

    /**
     * Reads spawns from XML and populates the map.
     * Supports <spawns>/<spawn>, <monsters>/<monster>, and <npcs>/<npc>.
     */
    static Result read(const std::filesystem::path& path,
                       Domain::ChunkedMap& map,
                       SpawnKindFilter filter = SpawnKindFilter::All);
};

} // namespace IO
} // namespace MapEditor
