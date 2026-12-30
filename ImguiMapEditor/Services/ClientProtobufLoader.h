#pragma once

#include "Domain/ClientVersion.h"
#include "IO/Protobuf/ProtobufSpriteStore.h"
#include "IO/Readers/DatReaderBase.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace MapEditor::Services {

struct ProtobufClientLoadResult {
  bool success = false;
  bool cancelled = false;
  std::string error;
  IO::DatResult dat_result;
  std::shared_ptr<IO::ProtobufSpriteStore> sprite_store;
};

/**
 * Loads Protobuf client assets (catalog-content.json, appearances.dat, and
 * ProtobufSpriteStore) into normalized DatResult + sprite store outputs.
 */
class ClientProtobufLoader {
public:
  using ProgressCallback =
      std::function<void(int percent, const std::string &status)>;

  [[nodiscard]] static ProtobufClientLoadResult load(
      const std::filesystem::path &client_path,
      const Domain::ClientVersion &client_version,
      ProgressCallback progress = nullptr,
      const std::function<bool()> &is_cancelled = {});
};

} // namespace MapEditor::Services
