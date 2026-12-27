#pragma once

#include "IO/Spawns/ISpawnCodec.h"
#include <memory>
#include <string_view>
#include <vector>

namespace MapEditor::IO {

class SpawnCodecRegistry {
public:
  SpawnCodecRegistry() = default;

  void registerCodec(std::unique_ptr<ISpawnCodec> codec);

  [[nodiscard]] const ISpawnCodec *find(std::string_view codec_id) const noexcept;
  [[nodiscard]] const ISpawnCodec *
  findForMode(Domain::SpawnStorageMode mode) const noexcept;
  [[nodiscard]] const ISpawnCodec *
  findForRootTag(std::string_view root_tag) const noexcept;

  [[nodiscard]] const std::vector<std::unique_ptr<ISpawnCodec>> &
  all() const noexcept {
    return codecs_;
  }

  [[nodiscard]] static SpawnCodecRegistry createDefault();

private:
  std::vector<std::unique_ptr<ISpawnCodec>> codecs_;
};

} // namespace MapEditor::IO
