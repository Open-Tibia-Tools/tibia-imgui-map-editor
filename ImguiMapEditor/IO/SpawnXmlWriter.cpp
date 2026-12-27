#include "SpawnXmlWriter.h"
#include "Domain/FormatRules.h"
#include "IO/Spawns/SpawnCodecRegistry.h"

namespace MapEditor::IO {

SpawnWriteResult SpawnXmlWriter::write(const std::filesystem::path &path,
                                       const Domain::ChunkedMap &map,
                                       const SpawnWriteOptions &options) {
  const auto registry = SpawnCodecRegistry::createDefault();
  const ISpawnCodec *codec = nullptr;
  if (options.filter == SpawnKindFilter::All) {
    codec = registry.find(map.getFormatProfile().spawn_codec_id);
    if (!codec || codec->storageMode() != Domain::SpawnStorageMode::Unified) {
      codec = registry.find(Domain::SpawnCodecs::kTfsUnified);
    }
  } else {
    codec = registry.find(Domain::SpawnCodecs::kCanarySplit);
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
