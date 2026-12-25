#include "ClientAssetDetector.h"
#include "IO/Flags/CanonicalFlags.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <optional>
#include <span>
#include <system_error>
#include <tuple>
#include <vector>

#include <spdlog/spdlog.h>

namespace MapEditor::Services::detail {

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

struct OtfiFeatureHint {
  std::optional<bool> extended, frame_durations, frame_groups;
};

namespace {

constexpr size_t kMaxSampleOffsets = 48u;
constexpr size_t kMaxProbeSpritePixels = 384u * 384u;
constexpr size_t kMaxDatFileBytes = 256u * 1024u * 1024u;
constexpr uint32_t kMaxProbeSpriteCount = 3000000u;
constexpr uint32_t kMaxThingSprites = 100000u;

struct DatProbeCandidate {
  uint8_t generation = 0;
  Domain::DatFormat format = Domain::DatFormat::Unknown;
  bool extended = false, frame_durations = false, frame_groups = false;
  size_t warning_signals = 0;
};

struct DatWalkConfig {
  const std::array<uint8_t, 256> *table = nullptr;
  bool has_offset_payload = true, read_pattern_z = true;
  bool extended = false, frame_durations = false, frame_groups = false;
  bool allow_empty_frame_groups = false;
};

struct MemReader {
  std::span<const uint8_t> bytes;
  size_t pos = 0;

  [[nodiscard]] bool skip(size_t n) noexcept {
    if (n > bytes.size() - pos) return false;
    pos += n;
    return true;
  }
  [[nodiscard]] bool readU8(uint8_t &out) noexcept {
    if (bytes.size() - pos < 1u) return false;
    out = bytes[pos++];
    return true;
  }
  [[nodiscard]] bool readU16(uint16_t &out) noexcept {
    if (bytes.size() - pos < 2u) return false;
    out = static_cast<uint16_t>(bytes[pos] | (static_cast<uint16_t>(bytes[pos + 1]) << 8u));
    pos += 2u;
    return true;
  }
  [[nodiscard]] bool readU32(uint32_t &out) noexcept {
    if (bytes.size() - pos < 4u) return false;
    out = static_cast<uint32_t>(bytes[pos]) | (static_cast<uint32_t>(bytes[pos + 1]) << 8u) |
          (static_cast<uint32_t>(bytes[pos + 2]) << 16u) | (static_cast<uint32_t>(bytes[pos + 3]) << 24u);
    pos += 4u;
    return true;
  }
};

[[nodiscard]] Domain::DatFormat formatForGenFlags(uint8_t gen, bool ext, bool dur, bool grp) noexcept {
  switch (gen) {
  case 1: return Domain::DatFormat::Format710;
  case 2: return Domain::DatFormat::Format74;
  case 3: return Domain::DatFormat::Format755;
  case 4: return Domain::DatFormat::Format78;
  case 5: return ext ? Domain::DatFormat::Format96 : Domain::DatFormat::Format86;
  case 6: return grp ? Domain::DatFormat::Format1057
                     : (dur ? Domain::DatFormat::Format1050 : Domain::DatFormat::Format1010);
  default: return Domain::DatFormat::Unknown;
  }
}

[[nodiscard]] uint8_t generationForDatFormat(Domain::DatFormat fmt) noexcept {
  switch (fmt) {
  case Domain::DatFormat::Format710: return 1;
  case Domain::DatFormat::Format74: return 2;
  case Domain::DatFormat::Format755: return 3;
  case Domain::DatFormat::Format78: return 4;
  case Domain::DatFormat::Format86:
  case Domain::DatFormat::Format96: return 5;
  case Domain::DatFormat::Format1010:
  case Domain::DatFormat::Format1050:
  case Domain::DatFormat::Format1057: return 6;
  default: return 0;
  }
}

[[nodiscard]] std::pair<uint8_t, Domain::DatFormat> resolveHintGenFormat(const ClientVersionHint &h) noexcept {
  if (uint8_t gen = generationForDatFormat(h.dat_format); gen != 0) return {gen, h.dat_format};
  const uint32_t v = h.version;
  if (v < 710u) return {0, Domain::DatFormat::Unknown};
  if (v < 740u) return {1, Domain::DatFormat::Format710};
  if (v < 755u) return {2, Domain::DatFormat::Format74};
  if (v < 780u) return {3, Domain::DatFormat::Format755};
  if (v < 855u) return {4, Domain::DatFormat::Format78};
  if (v < 1000u) return {5, h.extended ? Domain::DatFormat::Format96 : Domain::DatFormat::Format86};
  return {6, h.frame_groups ? Domain::DatFormat::Format1057
                            : (h.frame_durations ? Domain::DatFormat::Format1050 : Domain::DatFormat::Format1010)};
}

[[nodiscard]] const std::array<uint8_t, 256> &flagTableForGeneration(uint8_t gen) noexcept {
  using namespace IO::CanonicalFlags;
  switch (gen) {
  case 1: return FLAG_TABLE_GEN1;
  case 2: return FLAG_TABLE_GEN2;
  case 3: return FLAG_TABLE_GEN3;
  case 4: return FLAG_TABLE_GEN4;
  case 5: return FLAG_TABLE_GEN5;
  default: return FLAG_TABLE_GEN6;
  }
}

[[nodiscard]] bool skipThingFlags(MemReader &r, const DatWalkConfig &cfg) noexcept {
  using namespace IO::CanonicalFlags;
  for (size_t count = 0; count < 256u; ++count) {
    uint8_t raw = 0;
    if (!r.readU8(raw)) return false;
    if (raw == LAST) return true;
    const uint8_t flag = (*cfg.table)[raw];
    if (flag == LAST) return false;
    switch (flag) {
    case GROUND: case WRITABLE: case WRITABLE_ONCE: case HAS_ELEVATION:
    case MINI_MAP: case LENS_HELP: case CLOTH: case DEFAULT_ACTION:
      if (!r.skip(2u)) return false;
      break;
    case HAS_LIGHT: if (!r.skip(4u)) return false; break;
    case HAS_OFFSET: if (cfg.has_offset_payload && !r.skip(4u)) return false; break;
    case HAS_BONES: if (!r.skip(16u)) return false; break;
    case NPC_SALE_DATA: if (!r.skip(6u)) return false; break;
    case MARKET_ITEM: {
      uint16_t len = 0;
      if (!r.skip(6u) || !r.readU16(len) || !r.skip(static_cast<size_t>(len) + 4u)) return false;
      break;
    }
    default: break;
    }
  }
  return false;
}

[[nodiscard]] std::optional<uint32_t> skipPatternGroup(MemReader &r, const DatWalkConfig &cfg,
                                                       size_t &warnings) noexcept {
  uint8_t w = 0, h = 0, layers = 0, px = 0, py = 0, pz = 1, frames = 0;
  if (!r.readU8(w) || !r.readU8(h)) return std::nullopt;
  if ((w > 1u || h > 1u) && !r.skip(1u)) return std::nullopt;
  if (!r.readU8(layers) || !r.readU8(px) || !r.readU8(py)) return std::nullopt;
  if (cfg.read_pattern_z && !r.readU8(pz)) return std::nullopt;
  if (!r.readU8(frames)) return std::nullopt;

  if (frames > 1u && cfg.frame_durations) {
    uint8_t anim_mode = 0;
    if (!r.readU8(anim_mode) || anim_mode > 1u) return std::nullopt;
    if (!r.skip(5u + static_cast<size_t>(frames) * 8u)) return std::nullopt;
  }

  const uint64_t total = static_cast<uint64_t>(w) * h * layers * px * py * pz * frames;
  if (total > kMaxThingSprites) return std::nullopt;
  if (!r.skip(static_cast<size_t>(total) * (cfg.extended ? 4u : 2u))) return std::nullopt;

  if (w > 8u || h > 8u || layers > 4u ||
      ((w > 0u || h > 0u) && (w == 0u || h == 0u || layers == 0u || px == 0u ||
                              py == 0u || pz == 0u || frames == 0u))) {
    ++warnings;
  }
  return static_cast<uint32_t>(total);
}

[[nodiscard]] bool skipCategory(MemReader &r, const DatWalkConfig &cfg, bool is_outfit,
                                uint32_t min_id, uint32_t max_id, size_t &warnings) noexcept {
  if (max_id < min_id) return true;
  for (uint32_t id = min_id; id <= max_id; ++id) {
    if (!skipThingFlags(r, cfg)) return false;
    if (!(cfg.frame_groups && is_outfit)) {
      if (!skipPatternGroup(r, cfg, warnings).has_value()) return false;
      continue;
    }
    uint8_t group_count = 0;
    if (!r.readU8(group_count)) return false;
    if (group_count == 0u) {
      if (!cfg.allow_empty_frame_groups) return false;
      continue;
    }
    if (group_count > 4u) return false;

    std::array<bool, 2> seen{false, false};
    size_t valid_groups = 0;
    for (uint8_t g = 0; g < group_count; ++g) {
      uint8_t raw_type = 0;
      if (!r.readU8(raw_type)) return false;
      if (raw_type <= 1u) {
        const uint8_t slot = (group_count == 1u) ? uint8_t{0} : raw_type;
        if (seen[slot] || !skipPatternGroup(r, cfg, warnings).has_value()) return false;
        seen[slot] = true;
        ++valid_groups;
      } else {
        const auto extra = skipPatternGroup(r, cfg, warnings);
        if (!extra.has_value() || *extra > 0u) return false;
      }
    }
    if (valid_groups == 0u && !cfg.allow_empty_frame_groups) return false;
  }
  return true;
}

[[nodiscard]] std::optional<DatProbeCandidate> tryProbeDatInMemory(
    std::span<const uint8_t> bytes, const DatProbeSummary &hdr,
    uint8_t gen, Domain::DatFormat fmt, bool ext, bool dur, bool grp, bool allow_empty) noexcept {
  MemReader r{bytes, 12u};
  const DatWalkConfig cfg{&flagTableForGeneration(gen), gen >= 3u, gen >= 3u, ext, dur, grp, allow_empty};
  size_t warnings = 0;
  if (!skipCategory(r, cfg, false, 100u, hdr.max_item_id, warnings) ||
      !skipCategory(r, cfg, true, 1u, hdr.max_outfit_id, warnings) ||
      !skipCategory(r, cfg, false, 1u, hdr.max_effect_id, warnings) ||
      !skipCategory(r, cfg, false, 1u, hdr.max_missile_id, warnings) ||
      r.pos != bytes.size()) {
    return std::nullopt;
  }
  return DatProbeCandidate{gen, fmt, ext, dur, grp, warnings};
}

[[nodiscard]] bool readSpriteCount(std::ifstream &file, bool extended, uint32_t &out) {
  if (extended) {
    file.read(reinterpret_cast<char *>(&out), 4);
    return file.good();
  }
  uint16_t compact = 0;
  file.read(reinterpret_cast<char *>(&compact), 2);
  if (!file) return false;
  out = compact;
  return true;
}

[[nodiscard]] bool validateSpriteRleStream(std::span<const uint8_t> blob, uint8_t bpp) noexcept {
  size_t read = 0, pixels = 0;
  while (read < blob.size()) {
    if (read + 4u > blob.size()) return false;
    const uint16_t trans = static_cast<uint16_t>(blob[read] | (blob[read + 1] << 8));
    const uint16_t colored = static_cast<uint16_t>(blob[read + 2] | (blob[read + 3] << 8));
    read += 4u;
    const size_t next = pixels + trans + colored;
    const size_t colored_bytes = static_cast<size_t>(colored) * bpp;
    if (next > kMaxProbeSpritePixels || read + colored_bytes > blob.size()) return false;
    read += colored_bytes;
    pixels = next;
  }
  return read == blob.size();
}

[[nodiscard]] std::optional<SprProbeSummary> evalSprLayout(std::ifstream &file, size_t file_size, bool extended) {
  const size_t header_prefix = extended ? 8u : 6u;
  if (file_size < header_prefix) return std::nullopt;
  file.clear();
  file.seekg(4, std::ios::beg);
  uint32_t sprite_count = 0;
  if (!readSpriteCount(file, extended, sprite_count) || sprite_count > kMaxProbeSpriteCount) return std::nullopt;
  const uint64_t data_start = header_prefix + static_cast<uint64_t>(sprite_count) * 4u;
  if (data_start > file_size) return std::nullopt;

  std::vector<uint32_t> offsets(sprite_count);
  if (sprite_count > 0u) {
    file.read(reinterpret_cast<char *>(offsets.data()),
              static_cast<std::streamsize>(static_cast<uint64_t>(sprite_count) * 4u));
    if (!file) return std::nullopt;
  }

  SprProbeSummary eval;
  eval.extended = extended;
  eval.sprite_count = sprite_count;
  std::vector<uint32_t> candidates;
  candidates.reserve(sprite_count);
  uint32_t prev_nz = 0;
  for (uint32_t off : offsets) {
    if (off == 0u) continue;
    if (off < data_start || static_cast<uint64_t>(off) + 5u > file_size) return std::nullopt;
    if (prev_nz != 0u && off < prev_nz) eval.monotonic = false;
    prev_nz = off;
    candidates.push_back(off);
  }

  eval.non_empty_sprites = candidates.size();
  const size_t stride = candidates.size() > kMaxSampleOffsets * 2u
                            ? candidates.size() / (kMaxSampleOffsets * 2u) : 1u;
  std::vector<uint8_t> blob;
  auto inspect = [&](uint32_t off) -> bool {
    file.clear();
    file.seekg(static_cast<std::streamoff>(off) + 3, std::ios::beg);
    uint16_t sz = 0;
    file.read(reinterpret_cast<char *>(&sz), 2);
    if (!file || static_cast<uint64_t>(off) + 5u + sz > file_size) return false;
    if (sz == 0u) return true;
    blob.resize(sz);
    file.read(reinterpret_cast<char *>(blob.data()), sz);
    if (!file) return false;
    ++eval.sampled_pixel_sprites;
    if (validateSpriteRleStream(blob, 3u)) ++eval.opaque_matches;
    if (validateSpriteRleStream(blob, 4u)) ++eval.alpha_matches;
    return true;
  };

  for (size_t i = 0; i < candidates.size() && eval.sampled_pixel_sprites < kMaxSampleOffsets; i += stride) {
    if (!inspect(candidates[i])) return std::nullopt;
  }
  if (eval.sampled_pixel_sprites == 0u && stride > 1u) {
    for (size_t i = 0; i < candidates.size() && eval.sampled_pixel_sprites < kMaxSampleOffsets; ++i) {
      if (!inspect(candidates[i])) return std::nullopt;
    }
  }
  eval.header_valid = true;
  return eval;
}

} // namespace

SprProbeSummary probeSprFile(const std::filesystem::path &spr_path) {
  SprProbeSummary best;
  std::ifstream file(spr_path, std::ios::binary | std::ios::ate);
  if (!file) return best;
  const std::streamoff end_off = file.tellg();
  if (end_off < 0) return best;
  const auto file_size = static_cast<size_t>(end_off);

  std::vector<SprProbeSummary> evals;
  for (bool extended : {false, true}) {
    if (auto e = evalSprLayout(file, file_size, extended)) evals.push_back(*e);
  }
  if (evals.empty()) return best;

  auto rank = [](const SprProbeSummary &s) {
    const size_t best_rle = std::max(s.opaque_matches, s.alpha_matches);
    const bool clean_rle = (s.sampled_pixel_sprites == 0u) || (best_rle == s.sampled_pixel_sprites);
    return std::tuple<bool, size_t, bool, size_t>(clean_rle, best_rle, s.monotonic, s.non_empty_sprites);
  };
  std::sort(evals.begin(), evals.end(), [&](const auto &a, const auto &b) { return rank(a) > rank(b); });

  best = evals.front();
  if (evals.size() > 1u) {
    const size_t r0 = std::max(evals[0].opaque_matches, evals[0].alpha_matches);
    const size_t r1 = std::max(evals[1].opaque_matches, evals[1].alpha_matches);
    best.extended_ambiguous = (r0 == r1) && (evals[0].monotonic == evals[1].monotonic);
  }
  best.transparency_ambiguous = (best.sampled_pixel_sprites == 0u || best.alpha_matches == best.opaque_matches);
  best.transparency = !best.transparency_ambiguous && (best.alpha_matches > best.opaque_matches);
  return best;
}

DatProbeSummary probeDatConsensus(const std::filesystem::path &dat_path, uint32_t dat_signature,
                                  const std::vector<ClientVersionHint> &hints,
                                  const OtfiFeatureHint &otfi_hint,
                                  Domain::ClientAssetDetectionResult &result) {
  DatProbeSummary hdr;
  std::ifstream stream(dat_path, std::ios::binary | std::ios::ate);
  if (!stream) {
    result.warnings.push_back("Could not open DAT file for probing: " +
                              Utils::fromUtf8Path(dat_path));
    return hdr;
  }
  const std::streamoff raw_size = stream.tellg();
  if (raw_size < 12 || static_cast<size_t>(raw_size) > kMaxDatFileBytes) {
    result.warnings.push_back("DAT file is too small or exceeds probing size limit.");
    return hdr;
  }
  std::vector<uint8_t> bytes(static_cast<size_t>(raw_size));
  stream.seekg(0, std::ios::beg);
  stream.read(reinterpret_cast<char *>(bytes.data()), raw_size);
  if (!stream) {
    result.warnings.push_back("Failed reading DAT file into memory for probing.");
    return hdr;
  }

  MemReader hr{bytes, 0u};
  if (!hr.readU32(hdr.signature) || !hr.readU16(hdr.max_item_id) ||
      !hr.readU16(hdr.max_outfit_id) || !hr.readU16(hdr.max_effect_id) || !hr.readU16(hdr.max_missile_id)) {
    result.warnings.push_back("Could not read 12-byte DAT header.");
    return hdr;
  }
  hdr.header_valid = true;

  std::vector<DatProbeCandidate> valid_candidates;
  auto add = [&](const DatProbeCandidate &c) {
    for (const auto &e : valid_candidates) {
      if (e.generation == c.generation && e.format == c.format && e.extended == c.extended &&
          e.frame_durations == c.frame_durations && e.frame_groups == c.frame_groups) return;
    }
    valid_candidates.push_back(c);
  };

  struct ProbeSpec { uint8_t gen; bool ext, dur, grp; };
  static constexpr std::array<ProbeSpec, 12> kCanonical{{
      {1, false, false, false}, {2, false, false, false}, {3, false, false, false},
      {4, false, false, false}, {5, false, false, false}, {5, true,  false, false},
      {6, false, false, false}, {6, false, true,  false}, {6, false, true,  true},
      {6, true,  false, false}, {6, true,  true,  false}, {6, true,  true,  true},
  }};

  auto run_pass = [&](bool allow_empty) {
    if (dat_signature != 0u) {
      for (const auto &h : hints) {
        if (h.dat_signature != dat_signature || h.source == Domain::ItemDataSource::Protobuf) continue;
        const auto [gen, fmt] = resolveHintGenFormat(h);
        if (gen == 0u) continue;
        if (auto c = tryProbeDatInMemory(bytes, hdr, gen, fmt, h.extended, h.frame_durations,
                                         h.frame_groups, allow_empty)) add(*c);
      }
    }
    if (otfi_hint.extended || otfi_hint.frame_durations || otfi_hint.frame_groups) {
      const bool ext = otfi_hint.extended.value_or(false);
      const bool dur = otfi_hint.frame_durations.value_or(false);
      const bool grp = otfi_hint.frame_groups.value_or(false);
      for (uint8_t gen = 1u; gen <= 6u; ++gen) {
        if (auto c = tryProbeDatInMemory(bytes, hdr, gen, formatForGenFlags(gen, ext, dur, grp),
                                         ext, dur, grp, allow_empty)) add(*c);
      }
    }
    if (std::any_of(valid_candidates.begin(), valid_candidates.end(),
                    [](const auto &c) { return c.warning_signals == 0u; })) return;
    for (const auto &s : kCanonical) {
      if (auto c = tryProbeDatInMemory(bytes, hdr, s.gen, formatForGenFlags(s.gen, s.ext, s.dur, s.grp),
                                       s.ext, s.dur, s.grp, allow_empty)) add(*c);
    }
    if (valid_candidates.empty()) {
      for (uint8_t gen = 1u; gen <= 6u; ++gen)
        for (bool ext : {false, true})
          for (bool dur : {false, true})
            for (bool grp : {false, true})
              if (auto c = tryProbeDatInMemory(bytes, hdr, gen, formatForGenFlags(gen, ext, dur, grp),
                                               ext, dur, grp, allow_empty)) add(*c);
    }
  };

  run_pass(false);
  if (valid_candidates.empty()) run_pass(true);
  if (valid_candidates.empty()) {
    result.warnings.push_back("DAT probing could not determine features.");
    return hdr;
  }

  const size_t min_w = std::min_element(valid_candidates.begin(), valid_candidates.end(),
      [](const auto &a, const auto &b) { return a.warning_signals < b.warning_signals; })->warning_signals;
  std::vector<DatProbeCandidate> clean;
  for (const auto &c : valid_candidates) if (c.warning_signals == min_w) clean.push_back(c);

  const auto &f = clean.front();
  auto unanimous = [&](auto proj) {
    return std::all_of(clean.begin(), clean.end(), [&](const auto &c) { return proj(c) == proj(f); });
  };
  if (unanimous([](const auto &c) { return c.format; })) result.dat_format = f.format;
  if (unanimous([](const auto &c) { return c.extended; })) result.extended = f.extended;
  if (unanimous([](const auto &c) { return c.frame_durations; })) result.frame_durations = f.frame_durations;
  if (unanimous([](const auto &c) { return c.frame_groups; })) result.frame_groups = f.frame_groups;

  spdlog::info("DAT consensus probe: {} candidate(s), {} clean (extended={}, durations={}, groups={})",
               valid_candidates.size(), clean.size(),
               result.extended ? (*result.extended ? "true" : "false") : "ambiguous",
               result.frame_durations ? (*result.frame_durations ? "true" : "false") : "ambiguous",
               result.frame_groups ? (*result.frame_groups ? "true" : "false") : "ambiguous");
  return hdr;
}

} // namespace MapEditor::Services::detail
