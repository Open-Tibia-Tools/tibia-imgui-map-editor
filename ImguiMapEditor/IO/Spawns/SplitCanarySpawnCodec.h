#pragma once

#include "IO/Spawns/ISpawnCodec.h"

namespace MapEditor::IO {

class SplitCanarySpawnCodec final : public ISpawnCodec {
public:
  [[nodiscard]] std::string_view codecId() const noexcept override;
  [[nodiscard]] std::string_view displayName() const noexcept override;
  [[nodiscard]] Domain::SpawnStorageMode
  storageMode() const noexcept override;
  [[nodiscard]] bool
  canReadRootTag(std::string_view root_tag) const noexcept override;

  [[nodiscard]] ParsedSpawnFile
  parseFile(const std::filesystem::path &path,
            const SpawnReadOptions &options) const override;

  [[nodiscard]] ParsedSpawnFile
  parseRoot(const pugi::xml_node &root, const std::filesystem::path &path,
            const SpawnReadOptions &options) const override;

  [[nodiscard]] SpawnReadResult
  read(const std::filesystem::path &path, Domain::ChunkedMap &map,
       const SpawnReadOptions &options) const override;

  [[nodiscard]] SpawnReadResult
  readRoot(const pugi::xml_node &root, const std::filesystem::path &path,
           Domain::ChunkedMap &map,
           const SpawnReadOptions &options) const override;

  [[nodiscard]] SpawnWriteResult
  write(const std::filesystem::path &path, const Domain::ChunkedMap &map,
        const SpawnWriteOptions &options) const override;
};

} // namespace MapEditor::IO
