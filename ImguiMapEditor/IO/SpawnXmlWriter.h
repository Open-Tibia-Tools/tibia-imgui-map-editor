#pragma once

#include "Domain/ChunkedMap.h"
#include "IO/SpawnXmlReader.h"
#include "IO/Spawns/ISpawnCodec.h"
#include <filesystem>
#include <string>
#include <vector>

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

  static bool write(const std::filesystem::path &path,
                    const Domain::ChunkedMap &map,
                    SpawnKindFilter filter = SpawnKindFilter::All,
                    std::string *error_out = nullptr,
                    std::vector<std::string> *warnings_out = nullptr);

private:
  SpawnXmlWriter() = delete;
};

} // namespace MapEditor::IO
