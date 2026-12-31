#include "Services/ClientProtobufLoader.h"

#include "IO/Protobuf/AppearancesCodec.h"
#include "IO/Protobuf/CatalogContentCodec.h"
#include "IO/Protobuf/ProtobufToDatConverter.h"

#include <spdlog/spdlog.h>
#include <utility>
#include <vector>

namespace MapEditor::Services {

ProtobufClientLoadResult ClientProtobufLoader::load(
    const std::filesystem::path &client_path,
    const Domain::ClientVersion &client_version,
    ProgressCallback progress,
    const std::function<bool()> &is_cancelled) {
  ProtobufClientLoadResult result;
  auto cancelled = [&]() noexcept {
    return is_cancelled && is_cancelled();
  };

  if (cancelled()) {
    result.cancelled = true;
    result.error = "Client loading cancelled";
    return result;
  }

  if (progress) progress(10, "Locating catalog-content.json...");
  const std::filesystem::path catalog_path =
      IO::CatalogContentCodec::findCatalogPath(client_version, client_path);
  if (catalog_path.empty()) {
    result.error = "Failed to locate catalog-content.json in client assets";
    return result;
  }

  std::string err;
  IO::CatalogContentDocument catalog_doc;
  if (!IO::CatalogContentCodec::loadFromFile(catalog_path, catalog_doc, err)) {
    result.error = "Failed to load catalog-content.json: " + err;
    return result;
  }
  std::vector<std::string> catalog_warnings;
  if (!catalog_doc.validate(catalog_warnings, err)) {
    result.error = "Invalid catalog-content.json: " + err;
    return result;
  }
  if (cancelled()) {
    result.cancelled = true;
    result.error = "Client loading cancelled";
    return result;
  }

  if (progress) progress(30, "Loading appearances...");
  const std::filesystem::path appearances_path =
      IO::CatalogContentCodec::findAppearancesPath(
          catalog_path, client_path, catalog_doc, client_version.getDatPath());
  if (appearances_path.empty()) {
    result.error =
        "Failed to locate appearances DAT file from catalog-content.json";
    return result;
  }

  IO::ProtobufAppearancesDocument app_doc;
  if (!IO::AppearancesCodec::loadFromFile(appearances_path, app_doc, err)) {
    result.error = "Failed to load appearances DAT: " + err;
    return result;
  }
  if (cancelled()) {
    result.cancelled = true;
    result.error = "Client loading cancelled";
    return result;
  }

  if (progress) progress(55, "Converting appearances...");
  std::vector<std::string> warnings;
  result.dat_result = IO::ProtobufToDatConverter::convert(app_doc, &warnings);
  if (!result.dat_result.success) {
    result.error = "Failed to convert appearances protobuf data";
    return result;
  }
  for (const auto &w : warnings) {
    spdlog::debug("ProtobufToDatConverter: {}", w);
  }
  if (cancelled()) {
    result.cancelled = true;
    result.error = "Client loading cancelled";
    return result;
  }

  if (progress) progress(75, "Initializing Protobuf sprite store...");
  result.sprite_store = std::make_shared<IO::ProtobufSpriteStore>(
      catalog_path.parent_path(), std::move(catalog_doc));
  result.success = true;
  return result;
}

} // namespace MapEditor::Services
