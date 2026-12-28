#include "IO/Spawns/SpawnCodecRegistry.h"
#include "IO/Spawns/SplitCanarySpawnCodec.h"
#include "IO/Spawns/UnifiedTfsSpawnCodec.h"

namespace MapEditor::IO {

void SpawnCodecRegistry::registerCodec(std::unique_ptr<ISpawnCodec> codec) {
  if (!codec) {
    return;
  }
  const std::string_view id = codec->codecId();
  for (auto &existing : codecs_) {
    if (existing && existing->codecId() == id) {
      existing = std::move(codec);
      return;
    }
  }
  codecs_.push_back(std::move(codec));
}

const ISpawnCodec *
SpawnCodecRegistry::find(std::string_view codec_id) const noexcept {
  if (codec_id.empty()) {
    return nullptr;
  }
  for (const auto &codec : codecs_) {
    if (codec && codec->codecId() == codec_id) {
      return codec.get();
    }
  }
  return nullptr;
}

const ISpawnCodec *
SpawnCodecRegistry::findForMode(Domain::SpawnStorageMode mode) const noexcept {
  for (const auto &codec : codecs_) {
    if (codec && codec->storageMode() == mode) {
      return codec.get();
    }
  }
  return nullptr;
}

const ISpawnCodec *
SpawnCodecRegistry::findForRootTag(std::string_view root_tag) const noexcept {
  for (const auto &codec : codecs_) {
    if (codec && codec->canReadRootTag(root_tag)) {
      return codec.get();
    }
  }
  return nullptr;
}

SpawnCodecRegistry SpawnCodecRegistry::createDefault() {
  SpawnCodecRegistry registry;
  registry.registerCodec(std::make_unique<UnifiedTfsSpawnCodec>());
  registry.registerCodec(std::make_unique<SplitCanarySpawnCodec>());
  return registry;
}

} // namespace MapEditor::IO
