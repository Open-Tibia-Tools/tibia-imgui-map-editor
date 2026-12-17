#include "ClientAssetDetector.h"
#include "ClientSignatureDetector.h"
#include "IO/Protobuf/AppearancesCodec.h"
#include "IO/Protobuf/CatalogContentCodec.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string_view>
#include <system_error>
#include <vector>

#include <spdlog/spdlog.h>

namespace MapEditor::Services {

namespace detail {
struct SprProbeSummary {
  bool header_valid = false;
  bool extended = false;
  bool extended_ambiguous = false;
  bool monotonic = true;
  uint32_t sprite_count = 0;
  size_t non_empty_sprites = 0;
  size_t sampled_pixel_sprites = 0;
  size_t opaque_matches = 0;
  size_t alpha_matches = 0;
};

SprProbeSummary probeSprFile(const std::filesystem::path &spr_path);
void probeDatConsensus(const std::filesystem::path &dat_path,
                       uint32_t dat_signature,
                       const std::map<uint32_t, Domain::ClientVersion> *versions,
                       Domain::ClientAssetDetectionResult &result);
} // namespace detail

namespace {

std::string toLowerCopy(std::string_view s) {
  std::string out(s);
  for (char &c : out) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return out;
}

bool isSafeRelative(std::string_view raw) {
  if (raw.empty()) {
    return false;
  }
  std::filesystem::path p(raw);
  if (p.is_absolute()) {
    return false;
  }
  for (const auto &part : p) {
    if (part == "..") {
      return false;
    }
  }
  return true;
}

std::filesystem::path resolveCandidate(const std::filesystem::path &base_dir,
                                       std::initializer_list<std::string_view> candidates) {
  std::error_code ec;
  for (std::string_view cand : candidates) {
    if (cand.empty()) {
      continue;
    }
    std::filesystem::path p(cand);
    std::filesystem::path full = p.is_absolute()
        ? p.lexically_normal()
        : (isSafeRelative(cand) ? (base_dir / p).lexically_normal() : std::filesystem::path{});
    if (!full.empty() && std::filesystem::is_regular_file(full, ec)) {
      return full;
    }
  }
  return {};
}

std::string toRelativeOrString(const std::filesystem::path &file,
                               const std::filesystem::path &base_dir) {
  std::error_code ec;
  auto rel = std::filesystem::relative(file, base_dir, ec);
  if (!ec && !rel.empty()) {
    std::string s = rel.generic_string();
    if (!s.starts_with("..") && s != ".") {
      return s;
    }
  }
  return file.generic_string();
}

std::optional<uint32_t> readU32FromFile(const std::filesystem::path &path,
                                        std::vector<std::string> &warnings) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    warnings.push_back("Could not open file: " + path.string());
    return std::nullopt;
  }
  uint32_t value = 0;
  file.read(reinterpret_cast<char *>(&value), 4);
  if (!file) {
    warnings.push_back("Could not read header from: " + path.string());
    return std::nullopt;
  }
  return value;
}

bool looksLikeProtobufHint(std::string_view meta, std::string_view spr) {
  const std::string m = toLowerCopy(meta);
  const std::string s = toLowerCopy(spr);
  return m.find("catalog-content") != std::string::npos ||
         m.find("appearances") != std::string::npos ||
         m.ends_with(".json") ||
         s.find("catalog-content") != std::string::npos ||
         s.ends_with(".json");
}

std::filesystem::path findAppearancesDat(const std::filesystem::path &catalog_dir,
                                         const std::filesystem::path &client_path,
                                         const IO::CatalogContentDocument &doc) {
  std::error_code ec;
  if (auto app_file = doc.appearancesFile()) {
    for (const auto &cand : {catalog_dir / *app_file,
                             client_path / *app_file,
                             client_path / "assets" / *app_file}) {
      if (std::filesystem::is_regular_file(cand, ec)) {
        return cand;
      }
    }
  }
  for (const auto &entry : std::filesystem::directory_iterator(catalog_dir, ec)) {
    if (!entry.is_regular_file(ec)) {
      continue;
    }
    const std::string fn = toLowerCopy(entry.path().filename().string());
    if ((fn.starts_with("appearances-") || fn == "appearances.dat") && fn.ends_with(".dat")) {
      return entry.path();
    }
  }
  return {};
}

void detectProtobuf(const std::filesystem::path &client_path,
                    const std::filesystem::path &catalog_path,
                    DetailedAssetDetection &out) {
  out.detected_source = Domain::ItemDataSource::Protobuf;
  out.catalog_path = catalog_path;
  out.base.transparency = true;
  out.base.extended = true;
  out.base.frame_durations = true;
  out.base.frame_groups = true;
  out.base.dat_signature = 0;
  out.base.spr_signature = 0;

  IO::CatalogContentDocument cat_doc;
  std::string err;
  if (!IO::CatalogContentCodec::loadFromFile(catalog_path, cat_doc, err)) {
    out.base.warnings.push_back("Failed to read catalog-content.json: " + err);
    return;
  }

  out.sprite_sheet_count = cat_doc.spriteSheets().size();
  out.base.sprites_file_name = toRelativeOrString(catalog_path, client_path);

  const std::filesystem::path appearances_path =
      findAppearancesDat(catalog_path.parent_path(), client_path, cat_doc);
  if (appearances_path.empty()) {
    out.base.warnings.push_back(
        "Appearances DAT file from catalog-content.json was not found.");
    return;
  }

  out.appearances_path = appearances_path;
  out.base.metadata_file_name = toRelativeOrString(appearances_path, client_path);

  IO::ProtobufAppearancesDocument app_doc;
  if (!IO::AppearancesCodec::loadFromFile(appearances_path, app_doc, err)) {
    out.base.warnings.push_back("Failed to parse appearances DAT: " + err);
    return;
  }

  out.object_count = app_doc.objects.size();
  out.outfit_count = app_doc.outfits.size();
  out.effect_count = app_doc.effects.size();
  out.missile_count = app_doc.missiles.size();

  spdlog::info("Protobuf asset detection: {} sheets, {} objects, {} outfits",
               out.sprite_sheet_count, out.object_count, out.outfit_count);
}

} // namespace

DetailedAssetDetection ClientAssetDetector::detectDetailed(
    const std::filesystem::path &client_path,
    const std::string &metadata_file,
    const std::string &sprites_file,
    const std::map<uint32_t, Domain::ClientVersion> *versions) {
  DetailedAssetDetection out;
  std::error_code ec;
  if (client_path.empty() || !std::filesystem::exists(client_path, ec)) {
    out.base.warnings.push_back("Client path does not exist: " + client_path.string());
    return out;
  }

  const auto catalog_cand = resolveCandidate(
      client_path, {sprites_file, metadata_file, "assets/catalog-content.json", "catalog-content.json"});
  const auto dat_cand = resolveCandidate(
      client_path, {metadata_file.empty() ? "Tibia.dat" : metadata_file, "Tibia.dat", "tibia.dat"});
  const auto spr_cand = resolveCandidate(
      client_path, {sprites_file.empty() ? "Tibia.spr" : sprites_file, "Tibia.spr", "tibia.spr"});

  const bool prefer_proto =
      !catalog_cand.empty() &&
      (looksLikeProtobufHint(metadata_file, sprites_file) || (dat_cand.empty() && spr_cand.empty()));

  if (prefer_proto) {
    detectProtobuf(client_path, catalog_cand, out);
    return out;
  }

  if (!dat_cand.empty()) {
    out.base.metadata_file_name = toRelativeOrString(dat_cand, client_path);
    out.base.dat_signature = readU32FromFile(dat_cand, out.base.warnings);
    if (out.base.dat_signature) {
      detail::probeDatConsensus(dat_cand, *out.base.dat_signature, versions, out.base);
    }
  } else {
    out.base.warnings.push_back("DAT file not found in: " + client_path.string());
  }

  if (!spr_cand.empty()) {
    out.base.sprites_file_name = toRelativeOrString(spr_cand, client_path);
    out.base.spr_signature = readU32FromFile(spr_cand, out.base.warnings);
    const auto spr = detail::probeSprFile(spr_cand);
    if (!spr.header_valid) {
      out.base.warnings.push_back("Could not derive SPR structure from binary.");
      out.base.transparency = false;
    } else {
      if (!spr.extended_ambiguous || spr.sampled_pixel_sprites > 0) {
        if (out.base.extended && *out.base.extended != spr.extended) {
          out.base.warnings.push_back("DAT and SPR disagree on extended flag. DAT takes precedence.");
        } else if (!out.base.extended) {
          out.base.extended = spr.extended;
        }
      }
      if (spr.sampled_pixel_sprites > 0) {
        out.base.transparency = (spr.alpha_matches > spr.opaque_matches);
      } else {
        out.base.transparency = false;
      }
    }
  } else {
    out.base.warnings.push_back("SPR file not found in: " + client_path.string());
  }

  if (!dat_cand.empty() || !spr_cand.empty()) {
    out.detected_source = Domain::ItemDataSource::DAT;
  }

  return out;
}

Domain::ClientAssetDetectionResult ClientAssetDetector::detect(
    const std::filesystem::path &client_path,
    const std::string &metadata_file,
    const std::string &sprites_file,
    const std::map<uint32_t, Domain::ClientVersion> *versions) {
  return detectDetailed(client_path, metadata_file, sprites_file, versions).base;
}

uint32_t ClientAssetDetector::detectVersion(
    const std::filesystem::path &folder,
    const std::map<uint32_t, Domain::ClientVersion> &versions) {
  return ClientSignatureDetector::detectFromFolder(folder, versions);
}

} // namespace MapEditor::Services
