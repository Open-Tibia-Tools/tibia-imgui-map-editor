#pragma once

#include "Domain/CreatureType.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace MapEditor::IO {

struct OtCreatureXmlResult {
  bool success = false;
  std::string error;
  std::vector<std::unique_ptr<Domain::CreatureType>> creatures;
  std::vector<std::string> warnings;
  size_t files_parsed = 0;
};

enum class CreatureXmlFileKind : uint8_t {
  Unknown,
  SpawnPlacements,
  CreatureDefinitions,
};

/**
 * Pure XML reader for OTServer / TFS / Canary / RME monster and NPC
 * definition XML files:
 *  - OT monster index: <monsters><monster name="..." file="rel/path.xml"/></monsters>
 *  - Standalone OT monster: <monster name="..."><look type="..." .../></monster>
 *  - Standalone OT NPC: <npc name="..."><look type="..." .../></npc>
 *    (uses filename stem as spawn lookup name, matching TFS/Canary/REDUX-WX)
 *  - RME bulk files: <creatures>, <monsters>, <npcs> inline definitions
 */
class OtCreatureXmlReader {
public:
  [[nodiscard]] static OtCreatureXmlResult
  read(const std::filesystem::path &path);

  [[nodiscard]] static CreatureXmlFileKind
  classifyXmlFile(const std::filesystem::path &path);
};

} // namespace MapEditor::IO
