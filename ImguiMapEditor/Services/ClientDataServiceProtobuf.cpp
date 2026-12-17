#include "ClientDataService.h"
#include "IO/Protobuf/AppearancesCodec.h"
#include "IO/Protobuf/CatalogContentCodec.h"
#include "IO/Protobuf/ProtobufToDatConverter.h"
#include <algorithm>
#include <cctype>
#include <spdlog/spdlog.h>
#include <system_error>

namespace MapEditor {
namespace Services {

namespace {

std::string toLowerCopy(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
    return static_cast<char>(std::tolower(ch));
  });
  return value;
}

bool isRegularFile(const std::filesystem::path &p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::is_regular_file(p, ec);
}

std::filesystem::path resolveProtobufCatalogPath(
    const std::filesystem::path &client_path,
    const Domain::ClientVersion &cv) {
  const auto cat = cv.getCatalogPath();
  if (isRegularFile(cat) && toLowerCopy(cat.extension().string()) == ".json") {
    return cat;
  }
  const auto spr = cv.getSprPath();
  if (isRegularFile(spr) && toLowerCopy(spr.extension().string()) == ".json") {
    return spr;
  }
  const auto dat = cv.getDatPath();
  if (!dat.empty()) {
    const auto sibling = dat.parent_path() / "catalog-content.json";
    if (isRegularFile(sibling)) {
      return sibling;
    }
  }
  for (const auto &base : {client_path, cv.getClientPath()}) {
    if (base.empty()) continue;
    for (const auto &rel : {base / "assets" / "catalog-content.json",
                            base / "catalog-content.json"}) {
      if (isRegularFile(rel)) {
        return rel;
      }
    }
  }
  return {};
}

std::filesystem::path resolveProtobufAppearancesPath(
    const std::filesystem::path &catalog_path,
    const std::filesystem::path &client_path,
    const Domain::ClientVersion &cv,
    const IO::CatalogContentDocument &doc) {
  if (auto app_file = doc.appearancesFile()) {
    for (const auto &cand : {catalog_path.parent_path() / *app_file,
                             client_path / *app_file,
                             client_path / "assets" / *app_file}) {
      if (isRegularFile(cand)) {
        return cand;
      }
    }
  }
  const auto dat = cv.getDatPath();
  if (isRegularFile(dat) && toLowerCopy(dat.extension().string()) == ".dat") {
    return dat;
  }
  std::error_code ec;
  for (const auto &entry : std::filesystem::directory_iterator(catalog_path.parent_path(), ec)) {
    if (!entry.is_regular_file(ec)) continue;
    const std::string fn = toLowerCopy(entry.path().filename().string());
    if ((fn.starts_with("appearances-") || fn == "appearances.dat") && fn.ends_with(".dat")) {
      return entry.path();
    }
  }
  return {};
}

} // namespace

ClientDataResult ClientDataService::loadProtobuf(
    const std::filesystem::path &client_path,
    const Domain::ClientVersion &client_version,
    LoadProgressCallback progress) {
  ClientDataResult result;

  if (progress) progress(10, "Locating catalog-content.json...");
  const std::filesystem::path catalog_path =
      resolveProtobufCatalogPath(client_path, client_version);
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
      resolveProtobufAppearancesPath(catalog_path, client_path, client_version, catalog_doc);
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
  protobuf_sprite_store_ = IO::ProtobufSpriteStore::createFromCatalogFile(catalog_path, err);
  if (!protobuf_sprite_store_) {
    result.error = "Failed to open Protobuf sprite store: " + err;
    return result;
  }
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

  spdlog::info("Protobuf client loaded: {} items, {} outfits, {} sprites ({} sheets)",
               result.item_count, result.outfit_count, result.sprite_count,
               protobuf_sprite_store_->sheetCount());
  if (progress) progress(100, "Done");
  return result;
}

} // namespace Services
} // namespace MapEditor
