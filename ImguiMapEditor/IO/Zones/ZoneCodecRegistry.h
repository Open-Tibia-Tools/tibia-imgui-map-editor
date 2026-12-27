#pragma once

#include "IZoneCodec.h"
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace MapEditor::IO {

class ZoneCodecRegistry {
public:
  ZoneCodecRegistry() = default;

  void registerCodec(std::unique_ptr<IZoneCodec> codec);

  [[nodiscard]] const IZoneCodec *find(std::string_view system_id) const noexcept;
  [[nodiscard]] const IZoneCodec *
  findByOtbmTileNode(uint8_t node_type) const noexcept;
  [[nodiscard]] std::unique_ptr<Domain::IZoneStore>
  createEmptyStore(std::string_view system_id) const;

  [[nodiscard]] const std::vector<std::unique_ptr<IZoneCodec>> &
  all() const noexcept {
    return codecs_;
  }

  [[nodiscard]] static ZoneCodecRegistry createDefault();

private:
  std::vector<std::unique_ptr<IZoneCodec>> codecs_;
};

[[nodiscard]] inline const ZoneCodecRegistry &
resolveZoneCodecRegistry(const ZoneCodecRegistry *provided,
                         std::optional<ZoneCodecRegistry> &fallback) {
  if (provided) {
    return *provided;
  }
  if (!fallback.has_value()) {
    fallback.emplace(ZoneCodecRegistry::createDefault());
  }
  return *fallback;
}

} // namespace MapEditor::IO
