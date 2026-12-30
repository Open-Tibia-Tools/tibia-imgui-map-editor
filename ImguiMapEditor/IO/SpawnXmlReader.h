#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Position.h"
#include "Domain/Spawn.h"
#include "IO/Spawns/ISpawnCodec.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace MapEditor {
namespace IO {

class SpawnXmlReader {
public:
  struct Result {
    bool success = false;
    std::string error;
    std::vector<std::string> warnings;
    int spawns_loaded = 0;
    int creatures_loaded = 0;
    int monster_groups_loaded = 0;
    int opaque_nodes_preserved = 0;
  };

  /**
   * Pure, non-mutating parse of a spawns XML file.
   * Delegates to SpawnCodecRegistry (<spawns>, <monsters>, <npcs>).
   */
  [[nodiscard]] static ParsedSpawnFile
  parseFile(const std::filesystem::path &path,
            SpawnKindFilter filter = SpawnKindFilter::All);

  [[nodiscard]] static ParsedSpawnFile
  parseFile(const std::filesystem::path &path, const SpawnReadOptions &options);

  [[nodiscard]] static Domain::Spawn
  makeSpawn(const Domain::Position &pos, int32_t radius,
            Domain::SpawnKind kind) noexcept;

  [[nodiscard]] static bool
  mergeSpawnData(Domain::Spawn &existing,
                 const Domain::Spawn &incoming) noexcept;

  [[nodiscard]] static bool
  expandSpawnRadiusForCreature(Domain::Spawn &activeSpawn,
                               const Domain::Position &spawnPos,
                               const Domain::Position &creaturePos, bool isNpc,
                               bool npcSplitContext) noexcept;

  [[nodiscard]] static bool
  appendUniqueCreatureAlternative(Domain::Creature &target,
                                  const Domain::CreatureAlternative &candidate);

  /**
   * Reads spawns from XML and populates the map using SpawnCodecRegistry.
   */
  static Result read(const std::filesystem::path &path,
                     Domain::ChunkedMap &map,
                     SpawnKindFilter filter = SpawnKindFilter::All);

  static Result read(const std::filesystem::path &path,
                     Domain::ChunkedMap &map, const SpawnReadOptions &options);

  static Result read(const std::filesystem::path &path,
                     Domain::ChunkedMap &map, const SpawnReadOptions &options,
                     const std::function<bool()> &is_cancelled);
};

} // namespace IO
} // namespace MapEditor
