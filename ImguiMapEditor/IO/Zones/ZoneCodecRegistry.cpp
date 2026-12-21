#include "ZoneCodecRegistry.h"
#include "CanaryZoneCodec.h"
#include "TfsZoneCodec.h"

namespace MapEditor::IO {

void ZoneCodecRegistry::registerCodec(std::unique_ptr<IZoneCodec> codec) {
  if (!codec) {
    return;
  }
  const std::string_view id = codec->systemId();
  for (auto &existing : codecs_) {
    if (existing && existing->systemId() == id) {
      existing = std::move(codec);
      return;
    }
  }
  codecs_.push_back(std::move(codec));
}

const IZoneCodec *
ZoneCodecRegistry::find(std::string_view system_id) const noexcept {
  if (system_id.empty()) {
    return nullptr;
  }
  for (const auto &codec : codecs_) {
    if (codec && codec->systemId() == system_id) {
      return codec.get();
    }
  }
  return nullptr;
}

const IZoneCodec *
ZoneCodecRegistry::findByOtbmTileNode(uint8_t node_type) const noexcept {
  for (const auto &codec : codecs_) {
    if (codec && codec->handlesOtbmTileNode(node_type)) {
      return codec.get();
    }
  }
  return nullptr;
}

std::unique_ptr<Domain::IZoneStore>
ZoneCodecRegistry::createEmptyStore(std::string_view system_id) const {
  const auto *codec = find(system_id);
  return codec ? codec->createEmptyStore() : nullptr;
}

ZoneCodecRegistry ZoneCodecRegistry::createDefault() {
  ZoneCodecRegistry registry;
  registry.registerCodec(std::make_unique<CanaryZoneCodec>());
  registry.registerCodec(std::make_unique<TfsZoneCodec>());
  return registry;
}

} // namespace MapEditor::IO
