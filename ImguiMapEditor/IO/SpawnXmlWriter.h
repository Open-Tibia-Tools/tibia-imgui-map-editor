#pragma once

#include "Domain/ChunkedMap.h"
#include "IO/Spawns/ISpawnCodec.h"
#include <filesystem>

namespace MapEditor::IO {

class SpawnCodecRegistry;

/**
 * Thin facade over SpawnCodecRegistry for writing spawn XML files.
 */
class SpawnXmlWriter {
public:
  [[nodiscard]] static SpawnWriteResult
  write(const std::filesystem::path &path, const Domain::ChunkedMap &map,
        const SpawnWriteOptions &options,
        const SpawnCodecRegistry *registry = nullptr);

private:
  SpawnXmlWriter() = delete;
};

} // namespace MapEditor::IO
