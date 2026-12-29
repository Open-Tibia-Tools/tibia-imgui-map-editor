#include "ClientAssetDetector.h"
#include "ClientSignatureDetector.h"
#include "IO/OtbReader.h"
#include "IO/OtfiReader.h"
#include "IO/Protobuf/AppearancesCodec.h"
#include "IO/Protobuf/CatalogContentCodec.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string_view>
#include <system_error>
#include <tuple>
#include <vector>
#include <spdlog/spdlog.h>

namespace MapEditor::Services {

namespace detail {
struct SprProbeSummary {
  bool header_valid = false, extended = false, extended_ambiguous = false;
  bool transparency = false, transparency_ambiguous = false, monotonic = true;
  uint32_t sprite_count = 0;
  size_t non_empty_sprites = 0, sampled_pixel_sprites = 0, opaque_matches = 0, alpha_matches = 0;
};
struct DatProbeSummary {
  bool header_valid = false;
  uint32_t signature = 0;
  uint16_t max_item_id = 0, max_outfit_id = 0, max_effect_id = 0, max_missile_id = 0;
};
struct OtfiFeatureHint { std::optional<bool> extended, frame_durations, frame_groups; };
SprProbeSummary probeSprFile(const std::filesystem::path &spr_path);
DatProbeSummary probeDatConsensus(const std::filesystem::path &dat_path, uint32_t dat_signature,
                                  const std::vector<ClientVersionHint> &hints,
                                  const OtfiFeatureHint &otfi_hint,
                                  Domain::ClientAssetDetectionResult &result);
} // namespace detail

namespace {

[[nodiscard]] bool isRegularFile(const std::filesystem::path &p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::is_regular_file(p, ec);
}

[[nodiscard]] bool isSafeRelative(std::string_view raw) {
  if (raw.empty()) return false;
  std::filesystem::path p = Utils::toUtf8Path(raw);
  if (p.is_absolute()) return false;
  for (const auto &part : p) if (part == "..") return false;
  return true;
}

[[nodiscard]] bool isJsonFileName(std::string_view raw) {
  return !raw.empty() && Utils::equalsIgnoreCaseAscii(Utils::fromUtf8Path(Utils::toUtf8Path(raw).extension()), ".json");
}

[[nodiscard]] std::filesystem::path resolveSinglePath(const std::filesystem::path &base_dir, std::string_view cand) {
  if (cand.empty()) return {};
  std::filesystem::path p = Utils::toUtf8Path(cand);
  std::filesystem::path full = p.is_absolute()
      ? p.lexically_normal()
      : (isSafeRelative(cand) ? (base_dir / p).lexically_normal() : std::filesystem::path{});
  return isRegularFile(full) ? full : std::filesystem::path{};
}

[[nodiscard]] std::filesystem::path resolveCandidate(const std::filesystem::path &base_dir,
                                                     std::initializer_list<std::string_view> cands) {
  for (std::string_view c : cands) if (auto f = resolveSinglePath(base_dir, c); !f.empty()) return f;
  return {};
}

[[nodiscard]] std::filesystem::path resolveCatalogCandidate(
    const std::filesystem::path &client_path, std::string_view meta, std::string_view spr) {
  if (isJsonFileName(spr)) if (auto f = resolveSinglePath(client_path, spr); !f.empty()) return f;
  if (isJsonFileName(meta)) if (auto f = resolveSinglePath(client_path, meta); !f.empty()) return f;
  return resolveCandidate(client_path, {"assets/catalog-content.json", "catalog-content.json"});
}

[[nodiscard]] std::string toRelativeOrString(const std::filesystem::path &file,
                                             const std::filesystem::path &base_dir) {
  std::error_code ec;
  if (auto rel = std::filesystem::relative(file, base_dir, ec); !ec && !rel.empty()) {
    std::string s = Utils::toGenericUtf8Path(rel);
    if (!s.starts_with("..") && s != ".") return s;
  }
  return Utils::fromUtf8Path(file.lexically_normal().make_preferred());
}

[[nodiscard]] std::optional<uint32_t> readU32FromFile(const std::filesystem::path &path,
                                                      std::vector<std::string> &warnings) {
  std::ifstream file(path, std::ios::binary);
  if (!file) { warnings.push_back("Could not open file: " + Utils::fromUtf8Path(path)); return std::nullopt; }
  uint32_t val = 0;
  if (!file.read(reinterpret_cast<char *>(&val), 4)) {
    warnings.push_back("Could not read header from: " + Utils::fromUtf8Path(path));
    return std::nullopt;
  }
  return val;
}

[[nodiscard]] bool looksLikeProtobufHint(std::string_view meta, std::string_view spr) {
  return Utils::containsInsensitive(meta, "catalog-content") ||
         Utils::containsInsensitive(meta, "appearances") ||
         Utils::endsWithInsensitive(meta, ".json") ||
         Utils::containsInsensitive(spr, "catalog-content") ||
         Utils::endsWithInsensitive(spr, ".json");
}

[[nodiscard]] std::vector<std::filesystem::path>
listFilesByExtension(const std::filesystem::path &dir, std::string_view lower_ext) {
  std::vector<std::filesystem::path> files;
  std::error_code ec;
  for (const auto &e : std::filesystem::directory_iterator(dir, ec)) {
    if (e.is_regular_file(ec) && Utils::equalsIgnoreCaseAscii(Utils::fromUtf8Path(e.path().extension()), lower_ext)) files.push_back(e.path());
  }
  std::sort(files.begin(), files.end(), [](const auto &a, const auto &b) {
    return Utils::compareIgnoreCaseAscii(Utils::fromUtf8Path(a.filename()), Utils::fromUtf8Path(b.filename())) < 0;
  });
  return files;
}

[[nodiscard]] std::filesystem::path findFileIgnoreCase(const std::filesystem::path &dir, std::string_view lower_name) {
  std::error_code ec;
  for (const auto &e : std::filesystem::directory_iterator(dir, ec)) {
    if (e.is_regular_file(ec) && Utils::equalsIgnoreCaseAscii(Utils::fromUtf8Path(e.path().filename()), lower_name)) return e.path();
  }
  return {};
}

[[nodiscard]] std::optional<IO::OtfiMetadata> tryLoadOtfi(
    const std::filesystem::path &otfi_path, const std::filesystem::path &client_path, DetailedAssetDetection &out) {
  if (otfi_path.empty()) return std::nullopt;
  auto parsed = IO::OtfiReader::loadFromFile(otfi_path);
  if (parsed) out.otfi_file_name = toRelativeOrString(otfi_path, client_path);
  else out.base.warnings.push_back("Found OTFI file '" + Utils::fromUtf8Path(otfi_path.filename()) + "' but failed to parse it.");
  return parsed;
}

[[nodiscard]] std::filesystem::path findPreDiscoveryOtfi(const std::filesystem::path &client_path,
                                                         std::string_view metadata_file) {
  if (auto p = findFileIgnoreCase(client_path, "tibia.otfi"); !p.empty()) return p;
  if (const auto all = listFilesByExtension(client_path, ".otfi"); all.size() == 1u) return all.front();
  if (!metadata_file.empty() && !isJsonFileName(metadata_file)) {
    if (auto meta = resolveSinglePath(client_path, metadata_file); !meta.empty()) {
      const auto sib = IO::OtfiReader::resolveSiblingPath(meta);
      return isRegularFile(sib) ? sib : findFileIgnoreCase(meta.parent_path(), Utils::fromUtf8Path(sib.filename()));
    }
  }
  return {};
}

[[nodiscard]] std::filesystem::path findAppearancesDat(const std::filesystem::path &catalog_dir,
                                                       const std::filesystem::path &client_path,
                                                       const IO::CatalogContentDocument &doc) {
  if (auto app = doc.appearancesFile()) {
    const std::filesystem::path app_rel = Utils::toUtf8Path(*app);
    for (const auto &c : {catalog_dir / app_rel, client_path / app_rel,
                          client_path / "assets" / app_rel})
      if (isRegularFile(c)) return c;
  }
  std::error_code ec;
  for (const auto &e : std::filesystem::directory_iterator(catalog_dir, ec)) {
    if (!e.is_regular_file(ec)) continue;
    const std::string fn = Utils::toLowerAscii(Utils::fromUtf8Path(e.path().filename()));
    if ((fn.starts_with("appearances-") || fn == "appearances.dat") && fn.ends_with(".dat")) return e.path();
  }
  return {};
}

[[nodiscard]] std::filesystem::path resolveBundledVersionDir(
    const std::filesystem::path &bundled_data_root, const std::optional<std::string> &matched_data_dir,
    const std::optional<uint32_t> &matched_version) {
  std::string dir_name;
  if (matched_data_dir && !matched_data_dir->empty()) {
    std::filesystem::path p = Utils::toUtf8Path(*matched_data_dir);
    dir_name = (p.has_parent_path() && p.parent_path().filename() == "data") ? Utils::fromUtf8Path(p.filename()) : *matched_data_dir;
  } else if (matched_version && *matched_version > 0u) {
    dir_name = std::to_string(*matched_version);
  }
  if (dir_name.empty()) return {};
  std::error_code ec;
  const auto root = bundled_data_root.empty() ? (std::filesystem::current_path(ec) / "data") : bundled_data_root;
  const auto cand = root / Utils::toUtf8Path(dir_name);
  return std::filesystem::is_directory(cand, ec) ? cand : std::filesystem::path{};
}

void detectCompanionItemFiles(const std::filesystem::path &client_path, const std::filesystem::path &bundled_dir,
                              bool is_protobuf, bool prefer_srv, DetailedAssetDetection &out) {
  if (!is_protobuf) {
    const std::initializer_list<std::string_view> db_names = prefer_srv
        ? std::initializer_list<std::string_view>{"items.srv", "items.otb", "items/items.srv", "items/items.otb"}
        : std::initializer_list<std::string_view>{"items.otb", "items.srv", "items/items.otb", "items/items.srv"};
    if (auto local = resolveCandidate(client_path, db_names); !local.empty()) {
      out.items_db_path = Utils::fromUtf8Path(local.lexically_normal().make_preferred());
      out.items_db_origin = AssetSourceOrigin::ClientFolder;
    } else if (!bundled_dir.empty()) {
      if (auto b = resolveCandidate(bundled_dir, db_names); !b.empty()) {
        out.items_db_path = Utils::fromUtf8Path(b.lexically_normal().make_preferred());
        out.items_db_origin = AssetSourceOrigin::BundledData;
      }
    }
  }
  // items.xml is always resolved strictly from bundled Data Directory unless explicitly overridden by user.
  if (!bundled_dir.empty()) {
    if (auto b = resolveCandidate(bundled_dir, {"items/items.xml", "items.xml"}); !b.empty()) {
      out.items_xml_path = Utils::fromUtf8Path(b.lexically_normal().make_preferred());
      out.items_xml_origin = AssetSourceOrigin::BundledData;
    }
  }
}

void matchBestHint(const std::vector<ClientVersionHint> &hints, uint32_t dat_sig, uint32_t spr_sig,
                   uint32_t otb_minor, uint32_t otb_major, DetailedAssetDetection &out) {
  const ClientVersionHint *best = nullptr;
  using RankKey = std::tuple<bool, bool, bool, bool, int, bool, bool, uint32_t>;
  RankKey best_key{};
  for (const auto &h : hints) {
    if (h.source == Domain::ItemDataSource::Protobuf) continue;
    const bool dat_ok = (dat_sig != 0u && h.dat_signature == dat_sig);
    const bool spr_ok = (spr_sig != 0u && h.spr_signature == spr_sig);
    const bool otb_ok = (otb_minor != 0u && h.otb_id == otb_minor &&
                         (otb_major == 0u || h.otb_major == 0u || h.otb_major == otb_major));
    if (!dat_ok && !spr_ok && !otb_ok) continue;
    int flag_score = 0;
    if (out.base.extended) flag_score += (*out.base.extended == h.extended) ? 1 : -1;
    if (out.base.frame_durations) flag_score += (*out.base.frame_durations == h.frame_durations) ? 1 : -1;
    if (out.base.frame_groups) flag_score += (*out.base.frame_groups == h.frame_groups) ? 1 : -1;
    const RankKey key{dat_ok && spr_ok, dat_ok || spr_ok, dat_ok, otb_ok,
                      flag_score, !h.data_directory.empty(), !h.is_template, h.version};
    if (!best || key > best_key) { best = &h; best_key = key; }
  }
  if (!best) return;
  out.matched_template_name = best->name; out.matched_version = best->version; out.matched_source = best->source;
  if (!best->data_directory.empty()) out.matched_data_directory = best->data_directory;
  if (best->otb_id != 0u) out.matched_otb_id = best->otb_id;
  if (best->otb_major != 0u) out.matched_otb_major = best->otb_major;
}

std::optional<std::string> resolveProtobufBundledDataDirName(
    const std::filesystem::path &bundled_data_root,
    const std::vector<ClientVersionHint> &hints) {
  // Prefer the latest Protobuf template's dataDirectory, then "1525-CrystalServer",
  // falling back to "1330" only when absent (e.g. minimal synthetic test fixtures).
  std::string hint_dir;
  uint32_t best_ver = 0;
  for (const auto &h : hints) {
    if (h.source == Domain::ItemDataSource::Protobuf &&
        !h.data_directory.empty() && h.version >= best_ver) {
      best_ver = h.version;
      hint_dir = h.data_directory;
    }
  }
  for (const std::string &cand :
       {hint_dir, std::string("1525-CrystalServer"), std::string("1330")}) {
    if (cand.empty()) continue;
    if (!resolveBundledVersionDir(bundled_data_root, cand, std::nullopt).empty()) {
      return cand;
    }
  }
  return std::nullopt;
}

void detectProtobuf(const std::filesystem::path &client_path, const std::filesystem::path &catalog_path,
                    const std::vector<ClientVersionHint> &hints,
                    const std::filesystem::path &bundled_data_root, DetailedAssetDetection &out) {
  out.detected_source = Domain::ItemDataSource::Protobuf;
  out.catalog_path = catalog_path;
  out.base.transparency = out.base.extended = out.base.frame_durations = out.base.frame_groups = true;
  out.base.dat_signature = out.base.spr_signature = 0;

  IO::CatalogContentDocument cat_doc;
  std::string err;
  if (!IO::CatalogContentCodec::loadFromFile(catalog_path, cat_doc, err)) {
    out.base.warnings.push_back("Failed to read catalog-content.json: " + err);
    return;
  }
  out.sprite_sheet_count = cat_doc.spriteSheets().size();
  out.sprite_count = cat_doc.maxSpriteId();
  out.base.sprites_file_name = toRelativeOrString(catalog_path, client_path);

  const auto app_path = findAppearancesDat(catalog_path.parent_path(), client_path, cat_doc);
  if (app_path.empty()) {
    out.base.warnings.push_back("Appearances DAT file from catalog-content.json was not found.");
    return;
  }
  out.appearances_path = app_path;
  out.base.metadata_file_name = toRelativeOrString(app_path, client_path);

  IO::ProtobufAppearancesDocument app_doc;
  if (!IO::AppearancesCodec::loadFromFile(app_path, app_doc, err)) {
    out.base.warnings.push_back("Failed to parse appearances DAT: " + err);
    return;
  }
  out.object_count = app_doc.objects.size(); out.outfit_count = app_doc.outfits.size();
  out.effect_count = app_doc.effects.size(); out.missile_count = app_doc.missiles.size();
  out.matched_data_directory = resolveProtobufBundledDataDirName(bundled_data_root, hints);
  const auto bundled_dir =
      resolveBundledVersionDir(bundled_data_root, out.matched_data_directory, std::nullopt);
  detectCompanionItemFiles(client_path, bundled_dir, true, false, out);
  spdlog::info("Protobuf asset detection: {} sheets, {} objects, {} outfits",
               out.sprite_sheet_count, out.object_count, out.outfit_count);
}

void reconcileOtfiMetadata(const IO::OtfiMetadata &otfi, DetailedAssetDetection &out) {
  if (otfi.sprite_size && *otfi.sprite_size != 32u)
    out.base.warnings.push_back(std::format("OTFI specifies non-standard sprite-size={}.", *otfi.sprite_size));
  if (otfi.sprite_data_size && *otfi.sprite_data_size != 4096u)
    out.base.warnings.push_back(std::format("OTFI specifies non-standard sprite-data-size={}.", *otfi.sprite_data_size));
  auto merge = [&](std::optional<bool> &det, const std::optional<bool> &val, std::string_view lbl) {
    if (!val) return;
    if (det && *det != *val) {
      out.base.warnings.push_back(std::format(
          "OTFI and binary probe disagree on {} (OTFI={}, binary={}). Using binary probe.",
          lbl, *val ? "true" : "false", *det ? "true" : "false"));
    } else if (!det) {
      det = *val;
    }
  };
  merge(out.base.extended, otfi.extended, "extended");
  merge(out.base.transparency, otfi.transparency, "transparency");
  merge(out.base.frame_durations, otfi.frame_durations, "frame-durations");
  merge(out.base.frame_groups, otfi.frame_groups, "frame-groups");
}

[[nodiscard]] std::filesystem::path resolveLegacySingleFile(
    const std::filesystem::path &client_path, const std::filesystem::path &otfi_dir,
    std::string_view configured, const std::optional<std::string> &otfi_name,
    std::string_view def_upper, std::string_view def_lower) {
  if (!configured.empty() && !isJsonFileName(configured)) {
    if (auto p = resolveSinglePath(client_path, configured); !p.empty()) return p;
  }
  if (otfi_name) {
    if (auto p = resolveSinglePath(otfi_dir, *otfi_name); !p.empty()) return p;
    if (auto p = resolveSinglePath(client_path, *otfi_name); !p.empty()) return p;
  }
  if (auto p = resolveCandidate(client_path, {def_upper, def_lower}); !p.empty()) return p;
  return findFileIgnoreCase(client_path, def_lower);
}

[[nodiscard]] std::filesystem::path findMatchingStem(
    const std::vector<std::filesystem::path> &files, std::string_view lower_stem) {
  for (const auto &f : files) if (Utils::equalsIgnoreCaseAscii(Utils::fromUtf8Path(f.stem()), lower_stem)) return f;
  return files.size() == 1u ? files.front() : std::filesystem::path{};
}

void discoverLegacyDatSprPair(const std::filesystem::path &client_path, const std::string &metadata_file,
                              const std::string &sprites_file, const std::optional<IO::OtfiMetadata> &otfi_meta,
                              std::filesystem::path &dat_cand, std::filesystem::path &spr_cand,
                              std::vector<std::string> &warnings) {
  const auto otfi_dir = (otfi_meta && !otfi_meta->source_path.empty())
                            ? otfi_meta->source_path.parent_path() : client_path;
  dat_cand = resolveLegacySingleFile(client_path, otfi_dir, metadata_file,
      otfi_meta ? otfi_meta->metadata_file : std::nullopt, "Tibia.dat", "tibia.dat");
  spr_cand = resolveLegacySingleFile(client_path, otfi_dir, sprites_file,
      otfi_meta ? otfi_meta->sprites_file : std::nullopt, "Tibia.spr", "tibia.spr");
  if (!dat_cand.empty() && !spr_cand.empty()) return;

  const auto dats = listFilesByExtension(client_path, ".dat");
  const auto sprs = listFilesByExtension(client_path, ".spr");
  if (dat_cand.empty() && spr_cand.empty()) {
    std::vector<std::pair<std::filesystem::path, std::filesystem::path>> pairs;
    for (const auto &d : dats) {
      const std::string stem = Utils::fromUtf8Path(d.stem());
      for (const auto &s : sprs) if (Utils::equalsIgnoreCaseAscii(Utils::fromUtf8Path(s.stem()), stem)) { pairs.emplace_back(d, s); break; }
    }
    if (!pairs.empty()) {
      std::tie(dat_cand, spr_cand) = pairs.front();
      if (pairs.size() > 1u)
        warnings.push_back(std::format("Multiple .dat/.spr pairs found; selected '{}' / '{}'.",
                                       Utils::fromUtf8Path(dat_cand.filename()), Utils::fromUtf8Path(spr_cand.filename())));
    } else {
      if (dats.size() == 1u) dat_cand = dats.front();
      if (sprs.size() == 1u) spr_cand = sprs.front();
    }
  } else if (dat_cand.empty()) dat_cand = findMatchingStem(dats, Utils::fromUtf8Path(spr_cand.stem()));
  else spr_cand = findMatchingStem(sprs, Utils::fromUtf8Path(dat_cand.stem()));
}

} // namespace

std::vector<ClientVersionHint> ClientAssetDetector::buildHintSnapshot(
    const std::map<uint32_t, Domain::ClientVersion> &versions,
    const std::vector<Domain::ClientTemplate> &templates) {
  std::vector<ClientVersionHint> snapshot;
  snapshot.reserve(versions.size() + templates.size());
  for (const auto &[idx, cv] : versions) {
    (void)idx;
    snapshot.push_back(ClientVersionHint{
        cv.getVersion(), cv.getName(), cv.getDataSource(),
        cv.getDatSignature(), cv.getSprSignature(), cv.getOtbVersion(), cv.getOtbMajor(),
        cv.supportsExtendedSprites(), cv.isTransparent(),
        cv.supportsFrameDurations(), cv.supportsFrameGroups(),
        cv.getDataDirectory(), false, cv.getDatFormat()});
  }
  for (const auto &t : templates) {
    snapshot.push_back(ClientVersionHint{
        t.version, t.name, t.data_source, t.dat_signature, t.spr_signature, t.otb_id, t.otb_major,
        t.extended, t.transparency, t.frame_durations, t.frame_groups, t.data_directory, true, t.dat_format});
  }
  return snapshot;
}

DetailedAssetDetection ClientAssetDetector::detectDetailed(
    const std::filesystem::path &client_path, const std::string &metadata_file,
    const std::string &sprites_file, const std::vector<ClientVersionHint> &hints,
    const std::filesystem::path &bundled_data_root) {
  DetailedAssetDetection out;
  std::error_code ec;
  if (client_path.empty() || !std::filesystem::exists(client_path, ec)) {
    out.fatal_error = "Client path does not exist: " + Utils::fromUtf8Path(client_path);
    out.base.warnings.push_back(out.fatal_error);
    return out;
  }

  // 1. Protobuf discovery (strictly requires .json catalog filename/extension)
  const auto catalog_cand = resolveCatalogCandidate(client_path, metadata_file, sprites_file);
  const bool has_explicit_legacy =
      (!metadata_file.empty() && !isJsonFileName(metadata_file) && !resolveSinglePath(client_path, metadata_file).empty()) ||
      (!sprites_file.empty() && !isJsonFileName(sprites_file) && !resolveSinglePath(client_path, sprites_file).empty());
  if (!catalog_cand.empty() && (looksLikeProtobufHint(metadata_file, sprites_file) || !has_explicit_legacy)) {
    detectProtobuf(client_path, catalog_cand, hints, bundled_data_root, out);
    return out;
  }

  // 2. .otfi discovery (`tibia.otfi` -> single `.otfi` -> stem-matched `.otfi`)
  auto otfi_meta = tryLoadOtfi(findPreDiscoveryOtfi(client_path, metadata_file), client_path, out);

  // 3. Legacy DAT/SPR discovery (configured -> OTFI -> Tibia.dat/spr -> stem-paired/single scan)
  std::filesystem::path dat_cand, spr_cand;
  discoverLegacyDatSprPair(client_path, metadata_file, sprites_file, otfi_meta,
                           dat_cand, spr_cand, out.base.warnings);
  if (!otfi_meta && !dat_cand.empty()) {
    const auto sib = IO::OtfiReader::resolveSiblingPath(dat_cand);
    otfi_meta = tryLoadOtfi(isRegularFile(sib) ? sib : findFileIgnoreCase(dat_cand.parent_path(), Utils::fromUtf8Path(sib.filename())),
                            client_path, out);
  }

  if (!dat_cand.empty()) {
    out.base.metadata_file_name = toRelativeOrString(dat_cand, client_path);
    out.base.dat_signature = readU32FromFile(dat_cand, out.base.warnings);
  } else out.base.warnings.push_back("DAT file not found in: " + Utils::fromUtf8Path(client_path));
  if (!spr_cand.empty()) {
    out.base.sprites_file_name = toRelativeOrString(spr_cand, client_path);
    out.base.spr_signature = readU32FromFile(spr_cand, out.base.warnings);
  } else out.base.warnings.push_back("SPR file not found in: " + Utils::fromUtf8Path(client_path));

  // 4. Explicit Tibia 11 'ENC3' encrypted archive check
  if ((out.base.dat_signature && *out.base.dat_signature == kEnc3Magic) ||
      (out.base.spr_signature && *out.base.spr_signature == kEnc3Magic)) {
    out.is_encrypted_enc3 = true;
    out.fatal_error =
        "Encrypted Tibia 11 ('ENC3') client archive detected. Encrypted ENC3 .dat/.spr files "
        "are not supported; please provide unencrypted legacy DAT/SPR files or a Tibia 12+ "
        "assets/catalog-content.json folder.";
    out.base.warnings.push_back(out.fatal_error);
    return out;
  }

  // 5. Binary DAT & SPR probing + OTFI reconciliation
  detail::OtfiFeatureHint otfi_hint;
  if (otfi_meta) otfi_hint = {otfi_meta->extended, otfi_meta->frame_durations, otfi_meta->frame_groups};
  if (!dat_cand.empty() && out.base.dat_signature) {
    if (const auto ds = detail::probeDatConsensus(dat_cand, *out.base.dat_signature, hints, otfi_hint, out.base); ds.header_valid) {
      out.object_count = (ds.max_item_id >= 100u) ? (ds.max_item_id - 99u) : 0u;
      out.outfit_count = ds.max_outfit_id; out.effect_count = ds.max_effect_id; out.missile_count = ds.max_missile_id;
    }
  }
  if (!spr_cand.empty()) {
    const auto spr = detail::probeSprFile(spr_cand);
    if (!spr.header_valid) {
      out.base.warnings.push_back("Could not derive SPR structure from binary.");
      out.base.transparency = (otfi_meta && otfi_meta->transparency) ? *otfi_meta->transparency : false;
    } else {
      out.sprite_count = spr.sprite_count;
      if (!spr.extended_ambiguous || spr.sampled_pixel_sprites > 0u) {
        if (out.base.extended && *out.base.extended != spr.extended)
          out.base.warnings.push_back("DAT and SPR disagree on extended flag. DAT takes precedence.");
        else if (!out.base.extended) out.base.extended = spr.extended;
      }
      out.base.transparency = !spr.transparency_ambiguous ? spr.transparency
          : ((otfi_meta && otfi_meta->transparency) ? *otfi_meta->transparency : false);
    }
  }
  if (otfi_meta) reconcileOtfiMetadata(*otfi_meta, out);
  if (!dat_cand.empty() || !spr_cand.empty()) out.detected_source = Domain::ItemDataSource::DAT;

  // 6. Signature/version hint matching & companion items.otb / items.srv / items.xml discovery
  uint32_t otb_minor = 0, otb_major = 0;
  if (auto local_otb = resolveCandidate(client_path, {"items.otb", "items/items.otb"}); !local_otb.empty()) {
    if (const auto info = IO::OtbReader::readVersionInfo(local_otb); info.valid) {
      otb_minor = info.minor_version; otb_major = info.major_version;
    }
  }
  matchBestHint(hints, out.base.dat_signature.value_or(0u), out.base.spr_signature.value_or(0u),
                otb_minor, otb_major, out);
  const auto bundled_dir = resolveBundledVersionDir(bundled_data_root, out.matched_data_directory, out.matched_version);
  detectCompanionItemFiles(client_path, bundled_dir, false, out.matched_source == Domain::ItemDataSource::SRV, out);
  return out;
}

DetailedAssetDetection ClientAssetDetector::detectDetailed(
    const std::filesystem::path &client_path, const std::string &metadata_file,
    const std::string &sprites_file, const std::map<uint32_t, Domain::ClientVersion> *versions,
    const std::filesystem::path &bundled_data_root) {
  auto hints = (versions && !versions->empty()) ? buildHintSnapshot(*versions, {}) : std::vector<ClientVersionHint>{};
  return detectDetailed(client_path, metadata_file, sprites_file, hints, bundled_data_root);
}

Domain::ClientAssetDetectionResult ClientAssetDetector::detect(
    const std::filesystem::path &client_path, const std::string &metadata_file,
    const std::string &sprites_file, const std::map<uint32_t, Domain::ClientVersion> *versions) {
  return detectDetailed(client_path, metadata_file, sprites_file, versions).base;
}

uint32_t ClientAssetDetector::detectVersion(const std::filesystem::path &folder,
                                            const std::map<uint32_t, Domain::ClientVersion> &versions) {
  return ClientSignatureDetector::detectFromFolder(folder, versions);
}

} // namespace MapEditor::Services
