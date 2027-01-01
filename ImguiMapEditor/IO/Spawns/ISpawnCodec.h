#pragma once

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Position.h"
#include "Domain/Spawn.h"
#include "Domain/SpawnOpaqueXml.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pugi {
class xml_node;
}

namespace MapEditor::IO {

enum class SpawnKindFilter : uint8_t {
  All = 0,
  MonstersOnly = 1,
  NpcsOnly = 2,
};

struct ParsedCreatureEntry {
  std::string name;
  Domain::Position pos;
  int32_t spawn_time = Config::Spawn::DEFAULT_SPAWN_TIME;
  int32_t direction = 0; // Server default: North (0)
  std::optional<uint32_t> weight;
  bool is_npc = false;
};

struct ParsedSpawnEntry {
  Domain::Position center;
  int32_t radius = 1;
  Domain::SpawnKind kind = Domain::SpawnKind::Monster | Domain::SpawnKind::Npc;
  std::vector<ParsedCreatureEntry> creatures;
  std::vector<Domain::TfsMonsterGroup> monster_groups;
  std::vector<std::string> opaque_children;
};

struct ParsedSpawnFile {
  bool success = false;
  std::string error;
  std::vector<std::string> warnings;
  Domain::SpawnKind incoming_kind =
      Domain::SpawnKind::Monster | Domain::SpawnKind::Npc;
  bool npc_split_context = false;
  std::vector<ParsedSpawnEntry> spawns;
  std::vector<std::string> opaque_root_nodes;
};

struct SpawnReadOptions {
  SpawnKindFilter filter = SpawnKindFilter::All;
  Domain::EffectiveFormatRules rules =
      Domain::resolveFormatRules(Domain::MapFormatProfile{});
  std::function<bool()> is_cancelled;
};

struct SpawnReadResult {
  bool success = false;
  std::string error;
  std::vector<std::string> warnings;
  int spawns_loaded = 0;
  int creatures_loaded = 0;
  int monster_groups_loaded = 0;
  int opaque_nodes_preserved = 0;
};

struct SpawnWriteOptions {
  SpawnKindFilter filter = SpawnKindFilter::All;
  Domain::EffectiveFormatRules rules =
      Domain::resolveFormatRules(Domain::MapFormatProfile{});
  bool omit_empty_spawns = true;
  std::function<bool()> is_cancelled;
};

struct SpawnWriteResult {
  bool success = false;
  std::string error;
  std::vector<std::string> warnings;
  size_t spawns_written = 0;
  size_t creatures_written = 0;
  size_t omitted_empty_spawns = 0;
};

class ISpawnCodec {
public:
  virtual ~ISpawnCodec() = default;

  [[nodiscard]] virtual std::string_view codecId() const noexcept = 0;
  [[nodiscard]] virtual std::string_view displayName() const noexcept = 0;
  [[nodiscard]] virtual Domain::SpawnStorageMode
  storageMode() const noexcept = 0;
  [[nodiscard]] virtual bool
  canReadRootTag(std::string_view root_tag) const noexcept = 0;

  [[nodiscard]] virtual ParsedSpawnFile
  parseFile(const std::filesystem::path &path,
            const SpawnReadOptions &options) const = 0;

  [[nodiscard]] virtual ParsedSpawnFile
  parseRoot(const pugi::xml_node &root, const std::filesystem::path &path,
            const SpawnReadOptions &options) const {
    (void)root;
    return parseFile(path, options);
  }

  [[nodiscard]] virtual SpawnReadResult
  read(const std::filesystem::path &path, Domain::ChunkedMap &map,
       const SpawnReadOptions &options) const = 0;

  [[nodiscard]] virtual SpawnReadResult
  readRoot(const pugi::xml_node &root, const std::filesystem::path &path,
           Domain::ChunkedMap &map, const SpawnReadOptions &options) const {
    (void)root;
    return read(path, map, options);
  }

  [[nodiscard]] virtual SpawnWriteResult
  write(const std::filesystem::path &path, const Domain::ChunkedMap &map,
        const SpawnWriteOptions &options) const = 0;
};

} // namespace MapEditor::IO
