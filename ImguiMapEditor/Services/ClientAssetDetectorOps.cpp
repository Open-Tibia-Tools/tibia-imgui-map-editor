#include "ClientAssetDetector.h"
#include "IO/Readers/DatReaderBase.h"
#include "IO/Readers/DatReaderFactory.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <span>
#include <system_error>
#include <tuple>
#include <vector>

#include <spdlog/spdlog.h>

namespace MapEditor::Services::detail {

namespace {

constexpr size_t kMaxSampleOffsets = 24;
constexpr size_t kMaxProbeSpritePixels = 384u * 384u;

struct DatProbeCandidate {
  uint8_t generation = 0;
  Domain::DatFormat format = Domain::DatFormat::Unknown;
  bool extended = false;
  bool frame_durations = false;
  bool frame_groups = false;
  size_t warning_signals = 0;
};

bool readSpriteCount(std::ifstream &file, bool extended, uint32_t &sprite_count) {
  if (extended) {
    file.read(reinterpret_cast<char *>(&sprite_count), 4);
    return file.good();
  }
  uint16_t compact = 0;
  file.read(reinterpret_cast<char *>(&compact), 2);
  if (!file) {
    return false;
  }
  sprite_count = compact;
  return true;
}

bool validateSpriteRleStream(std::span<const uint8_t> blob, uint8_t color_bpp) {
  if (blob.empty()) {
    return true;
  }
  size_t read = 0;
  size_t written_pixels = 0;

  while (read < blob.size()) {
    if (read + 4 > blob.size()) {
      return false;
    }
    const uint16_t transparent = static_cast<uint16_t>(blob[read] | (blob[read + 1] << 8));
    read += 2;
    const uint16_t colored = static_cast<uint16_t>(blob[read] | (blob[read + 1] << 8));
    read += 2;

    const size_t next_pixels = written_pixels + transparent + colored;
    if (next_pixels > kMaxProbeSpritePixels) {
      return false;
    }

    const size_t colored_bytes = static_cast<size_t>(colored) * color_bpp;
    if (read + colored_bytes > blob.size()) {
      return false;
    }

    read += colored_bytes;
    written_pixels = next_pixels;
  }

  return read == blob.size();
}

Domain::DatFormat formatForGenFlags(uint8_t gen, bool extended, bool durations, bool groups) {
  switch (gen) {
  case 1:
  case 2:
    return Domain::DatFormat::Format74;
  case 3:
    return Domain::DatFormat::Format755;
  case 4:
    return Domain::DatFormat::Format78;
  case 5:
    return extended ? Domain::DatFormat::Format96 : Domain::DatFormat::Format86;
  case 6:
    if (groups) {
      return Domain::DatFormat::Format1057;
    }
    if (durations) {
      return Domain::DatFormat::Format1050;
    }
    return Domain::DatFormat::Format1010;
  default:
    return Domain::DatFormat::Unknown;
  }
}

uint8_t generationForDatFormat(Domain::DatFormat fmt) {
  switch (fmt) {
  case Domain::DatFormat::Format74:
    return 2;
  case Domain::DatFormat::Format755:
    return 3;
  case Domain::DatFormat::Format78:
    return 4;
  case Domain::DatFormat::Format86:
  case Domain::DatFormat::Format96:
    return 5;
  case Domain::DatFormat::Format1010:
  case Domain::DatFormat::Format1050:
  case Domain::DatFormat::Format1057:
    return 6;
  case Domain::DatFormat::Unknown:
  default:
    return 0;
  }
}

size_t countSuspiciousThings(const IO::DatResult &dat_result) {
  size_t signals = 0;
  auto scan = [&](const std::vector<IO::ClientItem> &vec) {
    for (const auto &item : vec) {
      if (item.width == 0 || item.height == 0 || item.layers == 0 ||
          item.frames == 0 || item.pattern_x == 0 || item.pattern_y == 0 ||
          item.pattern_z == 0 || item.width > 8 || item.height > 8 ||
          item.layers > 4) {
        ++signals;
      }
    }
  };
  scan(dat_result.items);
  scan(dat_result.outfits);
  scan(dat_result.effects);
  scan(dat_result.missiles);
  return signals;
}

std::optional<DatProbeCandidate> tryProbeDatCandidate(
    const std::filesystem::path &dat_path,
    uint8_t generation,
    Domain::DatFormat format,
    bool extended,
    bool frame_durations,
    bool frame_groups) {
  try {
    auto reader = IO::DatReaderFactory::createForGeneration(generation);
    reader->setFeatureOverrides(extended, frame_durations, frame_groups);
    auto dat_result = reader->read(dat_path, 0);
    if (!dat_result.success) {
      return std::nullopt;
    }
    return DatProbeCandidate{
        .generation = generation,
        .format = format,
        .extended = extended,
        .frame_durations = frame_durations,
        .frame_groups = frame_groups,
        .warning_signals = countSuspiciousThings(dat_result),
    };
  } catch (...) {
    return std::nullopt;
  }
}

} // namespace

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

SprProbeSummary probeSprFile(const std::filesystem::path &spr_path) {
  SprProbeSummary best_summary;
  std::vector<SprProbeSummary> valid_evals;

  for (bool extended : {false, true}) {
    std::ifstream file(spr_path, std::ios::binary | std::ios::ate);
    if (!file) {
      continue;
    }
    const std::streamoff end_off = file.tellg();
    if (end_off < 0) {
      continue;
    }
    const auto file_size = static_cast<size_t>(end_off);
    const size_t header_prefix = extended ? 8u : 6u;
    if (file_size < header_prefix) {
      continue;
    }

    file.seekg(4, std::ios::beg);
    uint32_t sprite_count = 0;
    if (!readSpriteCount(file, extended, sprite_count)) {
      continue;
    }
    if (sprite_count > 3000000u) {
      continue;
    }

    const uint64_t data_start = header_prefix + static_cast<uint64_t>(sprite_count) * 4u;
    if (data_start > file_size) {
      continue;
    }

    std::vector<uint32_t> offsets(sprite_count);
    if (sprite_count > 0) {
      file.read(reinterpret_cast<char *>(offsets.data()),
                static_cast<std::streamsize>(sprite_count * 4u));
      if (!file) {
        continue;
      }
    }

    SprProbeSummary eval;
    eval.extended = extended;
    eval.sprite_count = sprite_count;

    bool offsets_valid = true;
    std::vector<uint32_t> candidate_offsets;
    candidate_offsets.reserve(sprite_count);
    uint32_t prev_nonzero = 0;
    for (uint32_t off : offsets) {
      if (off == 0) {
        continue;
      }
      if (off < data_start || static_cast<uint64_t>(off) + 5u > file_size) {
        offsets_valid = false;
        break;
      }
      if (prev_nonzero != 0 && off < prev_nonzero) {
        eval.monotonic = false;
      }
      prev_nonzero = off;
      candidate_offsets.push_back(off);
    }
    if (!offsets_valid) {
      continue;
    }

    eval.non_empty_sprites = candidate_offsets.size();
    const size_t stride = candidate_offsets.size() > kMaxSampleOffsets * 2u
                              ? candidate_offsets.size() / (kMaxSampleOffsets * 2u)
                              : 1u;

    auto inspect_offset = [&](uint32_t off) -> bool {
      file.seekg(static_cast<std::streamoff>(off) + 3, std::ios::beg);
      uint16_t compressed_size = 0;
      file.read(reinterpret_cast<char *>(&compressed_size), 2);
      if (!file || static_cast<uint64_t>(off) + 5u + compressed_size > file_size) {
        return false;
      }
      if (compressed_size == 0) {
        return true;
      }
      std::vector<uint8_t> blob(compressed_size);
      file.read(reinterpret_cast<char *>(blob.data()), compressed_size);
      if (!file) {
        return false;
      }
      ++eval.sampled_pixel_sprites;
      if (validateSpriteRleStream(blob, 3)) {
        ++eval.opaque_matches;
      }
      if (validateSpriteRleStream(blob, 4)) {
        ++eval.alpha_matches;
      }
      return true;
    };

    bool sample_ok = true;
    for (size_t i = 0; i < candidate_offsets.size() && eval.sampled_pixel_sprites < kMaxSampleOffsets; i += stride) {
      if (!inspect_offset(candidate_offsets[i])) {
        sample_ok = false;
        break;
      }
    }
    if (sample_ok && eval.sampled_pixel_sprites == 0 && stride > 1u) {
      for (size_t i = 0; i < candidate_offsets.size() && eval.sampled_pixel_sprites < kMaxSampleOffsets; ++i) {
        if (!inspect_offset(candidate_offsets[i])) {
          sample_ok = false;
          break;
        }
      }
    }
    if (!sample_ok) {
      continue;
    }

    eval.header_valid = true;
    valid_evals.push_back(eval);
  }

  if (valid_evals.empty()) {
    return best_summary;
  }

  auto rank = [](const SprProbeSummary &s) {
    const size_t best_rle = std::max(s.opaque_matches, s.alpha_matches);
    const bool clean_rle = (s.sampled_pixel_sprites == 0) || (best_rle == s.sampled_pixel_sprites);
    return std::tuple<bool, size_t, bool, size_t>(
        clean_rle, best_rle, s.monotonic, s.non_empty_sprites);
  };
  std::sort(valid_evals.begin(), valid_evals.end(),
            [&](const SprProbeSummary &a, const SprProbeSummary &b) {
              return rank(a) > rank(b);
            });

  best_summary = valid_evals.front();
  if (valid_evals.size() > 1) {
    const size_t r0 = std::max(valid_evals[0].opaque_matches, valid_evals[0].alpha_matches);
    const size_t r1 = std::max(valid_evals[1].opaque_matches, valid_evals[1].alpha_matches);
    best_summary.extended_ambiguous = (r0 == r1) && (valid_evals[0].monotonic == valid_evals[1].monotonic);
  }
  return best_summary;
}

void probeDatConsensus(const std::filesystem::path &dat_path,
                       uint32_t dat_signature,
                       const std::map<uint32_t, Domain::ClientVersion> *versions,
                       Domain::ClientAssetDetectionResult &result) {
  std::vector<DatProbeCandidate> valid_candidates;
  auto add_candidate = [&](const DatProbeCandidate &c) {
    for (const auto &e : valid_candidates) {
      if (e.generation == c.generation && e.format == c.format &&
          e.extended == c.extended && e.frame_durations == c.frame_durations &&
          e.frame_groups == c.frame_groups) {
        return;
      }
    }
    valid_candidates.push_back(c);
  };

  // 1. Try priority hints from known versions matching dat_signature
  if (versions && dat_signature != 0) {
    for (const auto &[idx, cv] : *versions) {
      (void)idx;
      if (cv.getDatSignature() != dat_signature ||
          cv.getDataSource() == Domain::ItemDataSource::Protobuf) {
        continue;
      }
      uint8_t gen = generationForDatFormat(cv.getDatFormat());
      Domain::DatFormat fmt = cv.getDatFormat();
      if (gen == 0 && cv.getVersion() >= 710) {
        if (cv.getVersion() < 740) { gen = 1; fmt = Domain::DatFormat::Format74; }
        else if (cv.getVersion() < 755) { gen = 2; fmt = Domain::DatFormat::Format74; }
        else if (cv.getVersion() < 780) { gen = 3; fmt = Domain::DatFormat::Format755; }
        else if (cv.getVersion() < 860) { gen = 4; fmt = Domain::DatFormat::Format78; }
        else if (cv.getVersion() < 1000) {
          gen = 5;
          fmt = cv.supportsExtendedSprites() ? Domain::DatFormat::Format96 : Domain::DatFormat::Format86;
        } else {
          gen = 6;
          fmt = cv.supportsFrameGroups() ? Domain::DatFormat::Format1057
              : (cv.supportsFrameDurations() ? Domain::DatFormat::Format1050 : Domain::DatFormat::Format1010);
        }
      }
      if (gen != 0) {
        if (auto c = tryProbeDatCandidate(dat_path, gen, fmt,
                                          cv.supportsExtendedSprites(),
                                          cv.supportsFrameDurations(),
                                          cv.supportsFrameGroups())) {
          add_candidate(*c);
        }
      }
    }
  }

  // 2. Exhaustive Gen 1..6 consensus probing if no clean hint matched
  const bool has_clean_hint = std::any_of(
      valid_candidates.begin(), valid_candidates.end(),
      [](const DatProbeCandidate &c) { return c.warning_signals == 0; });

  if (!has_clean_hint) {
    struct ProbeSpec { uint8_t gen; bool ext; bool dur; bool grp; };
    static constexpr std::array<ProbeSpec, 12> kSpecs{{
        {1, false, false, false},
        {2, false, false, false},
        {3, false, false, false},
        {4, false, false, false},
        {5, false, false, false},
        {5, true,  false, false},
        {6, false, false, false},
        {6, false, true,  false},
        {6, false, true,  true},
        {6, true,  false, false},
        {6, true,  true,  false},
        {6, true,  true,  true},
    }};
    for (const auto &s : kSpecs) {
      const auto fmt = formatForGenFlags(s.gen, s.ext, s.dur, s.grp);
      if (auto c = tryProbeDatCandidate(dat_path, s.gen, fmt, s.ext, s.dur, s.grp)) {
        add_candidate(*c);
      }
    }
  }

  if (valid_candidates.empty()) {
    result.warnings.push_back("DAT probing could not determine features.");
    return;
  }

  const size_t min_warnings = std::min_element(
      valid_candidates.begin(), valid_candidates.end(),
      [](const DatProbeCandidate &a, const DatProbeCandidate &b) {
        return a.warning_signals < b.warning_signals;
      })->warning_signals;

  std::vector<DatProbeCandidate> clean;
  for (const auto &c : valid_candidates) {
    if (c.warning_signals == min_warnings) {
      clean.push_back(c);
    }
  }

  const auto &first = clean.front();
  if (std::all_of(clean.begin(), clean.end(),
                  [&](const DatProbeCandidate &c) { return c.format == first.format; })) {
    result.dat_format = first.format;
  }
  if (std::all_of(clean.begin(), clean.end(),
                  [&](const DatProbeCandidate &c) { return c.extended == first.extended; })) {
    result.extended = first.extended;
  }
  if (std::all_of(clean.begin(), clean.end(),
                  [&](const DatProbeCandidate &c) { return c.frame_durations == first.frame_durations; })) {
    result.frame_durations = first.frame_durations;
  }
  if (std::all_of(clean.begin(), clean.end(),
                  [&](const DatProbeCandidate &c) { return c.frame_groups == first.frame_groups; })) {
    result.frame_groups = first.frame_groups;
  }

  spdlog::info("DAT consensus probe: {} candidate(s), {} clean (extended={}, durations={}, groups={})",
               valid_candidates.size(), clean.size(),
               result.extended.has_value() ? (*result.extended ? "true" : "false") : "ambiguous",
               result.frame_durations.has_value() ? (*result.frame_durations ? "true" : "false") : "ambiguous",
               result.frame_groups.has_value() ? (*result.frame_groups ? "true" : "false") : "ambiguous");
}

} // namespace MapEditor::Services::detail
