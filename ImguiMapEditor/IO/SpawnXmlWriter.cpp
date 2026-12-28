#include "SpawnXmlWriter.h"
#include "Domain/FormatRules.h"
#include "IO/Spawns/SpawnCodecRegistry.h"
#include <optional>

namespace MapEditor::IO {

SpawnWriteResult SpawnXmlWriter::write(const std::filesystem::path &path,
                                       const Domain::ChunkedMap &map,
                                       const SpawnWriteOptions &options,
                                       const SpawnCodecRegistry *registry) {
  std::optional<SpawnCodecRegistry> default_registry;
  const SpawnCodecRegistry &effective_registry =
      registry ? *registry : default_registry.emplace(SpawnCodecRegistry::createDefault());
  const Domain::SpawnStorageMode required_mode =
      (options.filter == SpawnKindFilter::All)
          ? Domain::SpawnStorageMode::Unified
          : Domain::SpawnStorageMode::SplitMonsterNpc;
  const ISpawnCodec *codec =
      effective_registry.find(map.getFormatProfile().spawn_codec_id);
  if (!codec || codec->storageMode() != required_mode) {
    codec = effective_registry.find(
        required_mode == Domain::SpawnStorageMode::Unified
            ? Domain::SpawnCodecs::kTfsUnified
            : Domain::SpawnCodecs::kCanarySplit);
  }
  if (!codec) {
    SpawnWriteResult res;
    res.error = "No spawn codec registered for requested output mode";
    return res;
  }
  return codec->write(path, map, options);
}

bool SpawnXmlWriter::write(const std::filesystem::path &path,
                           const Domain::ChunkedMap &map,
                           SpawnKindFilter filter, std::string *error_out,
                           std::vector<std::string> *warnings_out) {
  SpawnWriteOptions options;
  options.filter = filter;
  options.rules = Domain::resolveFormatRules(
      map.getFormatProfile(), nullptr, map.getVersion().items_major_version,
      map.getVersion().items_minor_version);
  options.omit_empty_spawns = true;

  const SpawnWriteResult res = write(path, map, options);
  if (warnings_out && !res.warnings.empty()) {
    warnings_out->insert(warnings_out->end(), res.warnings.begin(),
                         res.warnings.end());
  }
  if (!res.success && error_out) {
    *error_out = res.error;
  }
  return res.success;
}

} // namespace MapEditor::IO
