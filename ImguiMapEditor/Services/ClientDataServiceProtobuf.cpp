#include "ClientDataService.h"
#include "IO/Protobuf/AppearancesCodec.h"
#include "IO/Protobuf/CatalogContentCodec.h"
#include "IO/Protobuf/ProtobufToDatConverter.h"
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Services {

ClientDataResult ClientDataService::loadProtobuf(
    const std::filesystem::path &client_path,
    const Domain::ClientVersion &client_version,
    LoadProgressCallback progress) {
  ClientDataResult result;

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

  if (progress) progress(30, "Loading appearances...");
  const std::filesystem::path appearances_path =
      IO::CatalogContentCodec::findAppearancesPath(
          catalog_path, client_path, catalog_doc, client_version.getDatPath());
  if (appearances_path.empty()) {
    result.error = "Failed to locate appearances DAT file from catalog-content.json";
    return result;
  }

  IO::ProtobufAppearancesDocument app_doc;
  if (!IO::AppearancesCodec::loadFromFile(appearances_path, app_doc, err)) {
    result.error = "Failed to load appearances DAT: " + err;
    return result;
  }

  if (progress) progress(55, "Converting appearances...");
  std::vector<std::string> warnings;
  IO::DatResult dat_result = IO::ProtobufToDatConverter::convert(app_doc, &warnings);
  if (!dat_result.success) {
    result.error = "Failed to convert appearances protobuf data";
    return result;
  }
  for (const auto &w : warnings) {
    spdlog::debug("ProtobufToDatConverter: {}", w);
  }

  if (progress) progress(75, "Initializing Protobuf sprite store...");
  protobuf_sprite_store_ = std::make_shared<IO::ProtobufSpriteStore>(
      catalog_path.parent_path(), std::move(catalog_doc));
  spr_reader_.reset();
  sprite_source_ = protobuf_sprite_store_;

  if (progress) progress(90, "Resolving item definitions...");
  indexFragmentsAndStore({}, dat_result, Domain::ItemDataSource::Protobuf);

  result.item_count = dat_result.items.size();
  result.outfit_count = dat_result.outfits.size();
  result.effect_count = dat_result.effects.size();
  result.missile_count = dat_result.missiles.size();
  result.sprite_count = protobuf_sprite_store_->getSpriteCount();
  result.success = true;
  loaded_ = true;
  client_version_ = client_version.getVersion();
  ++catalog_epoch_;

  spdlog::info("Protobuf client loaded: {} items, {} outfits, {} sprites ({} sheets)",
               result.item_count, result.outfit_count, result.sprite_count,
               protobuf_sprite_store_->sheetCount());
  if (progress) progress(100, "Done");
  return result;
}

} // namespace Services
} // namespace MapEditor
