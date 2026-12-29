#include "SpawnXmlWriter.h"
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

} // namespace MapEditor::IO
