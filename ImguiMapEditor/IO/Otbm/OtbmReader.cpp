#include "OtbmReader.h"
#include "OtbmFastReader.h"
#include <utility>

namespace MapEditor::IO {

OtbmReadResult OtbmReader::read(const std::filesystem::path &path,
                                const Domain::ItemDefinitionStore *client_data,
                                OtbmProgressCallback progress,
                                const ZoneCodecRegistry *zone_codecs) {
  OtbmReadOptions options;
  options.client_data = client_data;
  options.zone_codecs = zone_codecs;
  options.progress = std::move(progress);
  return OtbmFastReader::read(path, options);
}

OtbmReadResult OtbmReader::read(const std::filesystem::path &path,
                                const OtbmReadOptions &options) {
  return OtbmFastReader::read(path, options);
}

} // namespace MapEditor::IO
