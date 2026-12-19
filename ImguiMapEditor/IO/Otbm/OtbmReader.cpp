#include "OtbmReader.h"
#include "OtbmFastReader.h"
#include <utility>

namespace MapEditor::IO {

OtbmReadResult OtbmReader::read(const std::filesystem::path &path,
                                const Domain::ItemDefinitionStore *client_data,
                                OtbmProgressCallback progress) {
  return OtbmFastReader::read(path, client_data, std::move(progress));
}

} // namespace MapEditor::IO
