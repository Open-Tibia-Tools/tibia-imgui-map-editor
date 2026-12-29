#include "IO/ClientAssetProbe.h"
#include "IO/Flags/CanonicalFlags.h"
#include "IO/Readers/DatWireCodec.h"
#include "IO/SprBinaryCodec.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <optional>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

#include <spdlog/spdlog.h>

namespace MapEditor::IO {
namespace {

constexpr size_t kMaxSampleOffsets = 48u;
constexpr size_t kMaxProbeSpritePixels = 384u * 384u;
constexpr size_t kMaxDatFileBytes = 256u * 1024u * 1024u;
constexpr uint32_t kMaxProbeSpriteCount = 3000000u;

struct DatProbeCandidate {
    uint8_t generation = 0;
    Domain::DatFormat format = Domain::DatFormat::Unknown;
    bool extended = false;
    bool frame_durations = false;
    bool frame_groups = false;
    size_t warning_signals = 0;
};

struct DatProbeWalkConfig {
    const std::array<uint8_t, 256>* table = nullptr;
    bool has_offset_payload = true;
    DatWire::PatternParseConfig pattern{};
    bool frame_groups = false;
    bool allow_empty_frame_groups = false;
};

struct ProbePatternSink {
    size_t& warnings;

    void onDimensions(const DatWire::PatternDimensions& dims) noexcept {
        if (dims.hasSuspiciousDimensions()) {
            ++warnings;
        }
    }

    void onLegacyAnimation() noexcept {}

    [[nodiscard]] bool consumeFrameDurations(DatWire::SpanByteSource& src,
                                             uint8_t /*anim_mode*/,
                                             int32_t /*loop_count*/,
                                             uint8_t /*start_frame*/,
                                             uint8_t frames) noexcept {
        return src.skip(static_cast<size_t>(frames) * 8u);
    }

    [[nodiscard]] bool consumeSprites(DatWire::SpanByteSource& src,
                                      uint32_t sprite_count,
                                      bool uses_extended) noexcept {
        return src.skip(static_cast<size_t>(sprite_count) * (uses_extended ? 4u : 2u));
    }
};

[[nodiscard]] std::pair<uint8_t, Domain::DatFormat> resolveHintGenFormat(
    const DatProbeHint& hint) noexcept {
    if (const uint8_t gen = Domain::datGenerationForFormat(hint.dat_format); gen != 0u) {
        return {gen, hint.dat_format};
    }
    const Domain::DatFormat base_fmt = Domain::datFormatForVersion(hint.version);
    const uint8_t gen = Domain::datGenerationForFormat(base_fmt);
    if (gen == 0u) {
        return {0u, Domain::DatFormat::Unknown};
    }
    return {gen, Domain::datFormatForGenerationFlags(
                     gen,
                     {.extended = hint.extended,
                      .frame_durations = hint.frame_durations,
                      .frame_groups = hint.frame_groups})};
}

[[nodiscard]] bool skipThingFlags(DatWire::SpanByteSource& src,
                                  const DatProbeWalkConfig& cfg) noexcept {
    using namespace CanonicalFlags;
    DatWire::NullFlagSink sink;

    for (size_t count = 0; count < 256u; ++count) {
        uint8_t raw = 0;
        if (!src.readU8(raw)) {
            return false;
        }
        if (raw == LAST) {
            return true;
        }
        const uint8_t flag = (*cfg.table)[raw];
        if (flag == LAST) {
            return false;
        }
        if (flag == HAS_OFFSET && !cfg.has_offset_payload) {
            continue;
        }
        if (DatWire::dispatchCanonicalFlag(src, flag, sink) != DatWire::FlagStatus::Handled) {
            return false;
        }
    }
    return false;
}

[[nodiscard]] bool skipCategory(DatWire::SpanByteSource& src,
                                const DatProbeWalkConfig& cfg,
                                bool is_outfit,
                                uint32_t min_id,
                                uint32_t max_id,
                                size_t& warnings) noexcept {
    if (max_id < min_id) {
        return true;
    }
    ProbePatternSink pattern_sink{warnings};

    for (uint32_t id = min_id; id <= max_id; ++id) {
        if (!skipThingFlags(src, cfg)) {
            return false;
        }
        if (!(cfg.frame_groups && is_outfit)) {
            DatWire::PatternDimensions dims;
            if (DatWire::parsePatternGroup(src, cfg.pattern, pattern_sink, dims) !=
                DatWire::PatternStatus::Ok) {
                return false;
            }
            continue;
        }

        const auto grp_status = DatWire::parseOutfitFrameGroups(
            src,
            /*strict_slots=*/true,
            cfg.allow_empty_frame_groups,
            [&](DatWire::SpanByteSource& s, uint8_t /*slot*/, DatWire::PatternDimensions& dims) {
                return DatWire::parsePatternGroup(s, cfg.pattern, pattern_sink, dims);
            },
            [&](DatWire::SpanByteSource& s, DatWire::PatternDimensions& dims) {
                return DatWire::parsePatternGroup(s, cfg.pattern, pattern_sink, dims);
            });
        if (grp_status.status != DatWire::OutfitGroupStatus::Ok) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] std::optional<DatProbeCandidate> tryProbeDatInMemory(
    std::span<const uint8_t> bytes,
    const DatProbeSummary& hdr,
    uint8_t gen,
    Domain::DatFormat fmt,
    bool ext,
    bool dur,
    bool grp,
    bool allow_empty) noexcept {
    DatWire::SpanByteSource src{bytes, DatWire::kDatHeaderSize};
    const DatProbeWalkConfig cfg{
        .table = &CanonicalFlags::flagTableForGeneration(gen),
        .has_offset_payload = gen >= 3u,
        .pattern = DatWire::PatternParseConfig{
            .uses_extended = ext,
            .has_frame_durations = dur,
            .read_pattern_z = gen >= 3u,
            .validate_anim_mode = true,
        },
        .frame_groups = grp,
        .allow_empty_frame_groups = allow_empty,
    };

    size_t warnings = 0;
    if (!skipCategory(src, cfg, false, 100u, hdr.max_item_id, warnings) ||
        !skipCategory(src, cfg, true, 1u, hdr.max_outfit_id, warnings) ||
        !skipCategory(src, cfg, false, 1u, hdr.max_effect_id, warnings) ||
        !skipCategory(src, cfg, false, 1u, hdr.max_missile_id, warnings) ||
        src.pos != bytes.size()) {
        return std::nullopt;
    }
    return DatProbeCandidate{gen, fmt, ext, dur, grp, warnings};
}

[[nodiscard]] bool validateSpriteRleStream(std::span<const uint8_t> blob, uint8_t bpp) noexcept {
    return SprBinary::walkRleStream<true>(
        blob, bpp, kMaxProbeSpritePixels,
        [](size_t, uint16_t, std::span<const uint8_t>) noexcept { return true; });
}

[[nodiscard]] std::optional<SprProbeSummary> evalSprLayout(
    std::ifstream& file, size_t file_size, bool extended) {
    SprBinary::HeaderLayout hdr;
    std::vector<uint32_t> offsets;
    if (!SprBinary::readHeaderAndOffsets(file, file_size, extended, 0u,
                                         kMaxProbeSpriteCount, hdr, offsets)) {
        return std::nullopt;
    }

    SprProbeSummary eval;
    eval.extended = extended;
    eval.sprite_count = hdr.sprite_count;

    std::vector<uint32_t> candidates;
    candidates.reserve(hdr.sprite_count);
    uint32_t prev_nz = 0;
    for (uint32_t off : offsets) {
        if (off == 0u) continue;
        if (off < hdr.min_valid_offset || static_cast<uint64_t>(off) + 5u > file_size) {
            return std::nullopt;
        }
        if (prev_nz != 0u && off < prev_nz) {
            eval.monotonic = false;
        }
        prev_nz = off;
        candidates.push_back(off);
    }

    eval.non_empty_sprites = candidates.size();
    const size_t stride = candidates.size() > kMaxSampleOffsets * 2u
                              ? candidates.size() / (kMaxSampleOffsets * 2u)
                              : 1u;
    std::vector<uint8_t> blob;
    auto inspect = [&](uint32_t off) -> bool {
        bool is_empty = false;
        if (SprBinary::readCompressedAtOffset(file, off, hdr.min_valid_offset,
                                              file_size, blob, is_empty) !=
            SprBinary::PayloadReadError::Ok) {
            return false;
        }
        if (is_empty) {
            return true;
        }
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

std::optional<uint32_t> readU32Header(const std::filesystem::path& path,
                                      std::string* error_out) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        if (error_out) *error_out = "Could not open file: " + Utils::fromUtf8Path(path);
        return std::nullopt;
    }
    uint32_t val = 0;
    if (!file.read(reinterpret_cast<char*>(&val), sizeof(val))) {
        if (error_out) *error_out = "Could not read header from: " + Utils::fromUtf8Path(path);
        return std::nullopt;
    }
    return val;
}

SprProbeSummary probeSprFile(const std::filesystem::path& spr_path) {
    SprProbeSummary best;
    std::ifstream file(spr_path, std::ios::binary | std::ios::ate);
    if (!file) return best;
    const std::streamoff end_off = file.tellg();
    if (end_off < 0) return best;
    const auto file_size = static_cast<size_t>(end_off);

    std::vector<SprProbeSummary> evals;
    for (bool extended : {false, true}) {
        if (auto e = evalSprLayout(file, file_size, extended)) {
            evals.push_back(*e);
        }
    }
    if (evals.empty()) return best;

    auto rank = [](const SprProbeSummary& s) {
        const size_t best_rle = std::max(s.opaque_matches, s.alpha_matches);
        const bool clean_rle = (s.sampled_pixel_sprites == 0u) || (best_rle == s.sampled_pixel_sprites);
        return std::tuple<bool, size_t, bool, size_t>(
            clean_rle, best_rle, s.monotonic, s.non_empty_sprites);
    };
    std::sort(evals.begin(), evals.end(), [&](const auto& a, const auto& b) {
        return rank(a) > rank(b);
    });

    best = evals.front();
    if (evals.size() > 1u) {
        const size_t r0 = std::max(evals[0].opaque_matches, evals[0].alpha_matches);
        const size_t r1 = std::max(evals[1].opaque_matches, evals[1].alpha_matches);
        best.extended_ambiguous = (r0 == r1) && (evals[0].monotonic == evals[1].monotonic);
    }
    best.transparency_ambiguous =
        (best.sampled_pixel_sprites == 0u || best.alpha_matches == best.opaque_matches);
    best.transparency = !best.transparency_ambiguous && (best.alpha_matches > best.opaque_matches);
    return best;
}

DatProbeSummary probeDatConsensus(const std::filesystem::path& dat_path,
                                  uint32_t dat_signature,
                                  std::span<const DatProbeHint> hints,
                                  const OtfiFeatureHint& otfi_hint,
                                  Domain::ClientAssetDetectionResult& result) {
    DatProbeSummary hdr;
    std::ifstream stream(dat_path, std::ios::binary | std::ios::ate);
    if (!stream) {
        result.warnings.push_back("Could not open DAT file for probing: " +
                                  Utils::fromUtf8Path(dat_path));
        return hdr;
    }
    const std::streamoff raw_size = stream.tellg();
    if (raw_size < static_cast<std::streamoff>(DatWire::kDatHeaderSize) ||
        static_cast<size_t>(raw_size) > kMaxDatFileBytes) {
        result.warnings.push_back("DAT file is too small or exceeds probing size limit.");
        return hdr;
    }

    std::vector<uint8_t> bytes(static_cast<size_t>(raw_size));
    stream.seekg(0, std::ios::beg);
    stream.read(reinterpret_cast<char*>(bytes.data()), raw_size);
    if (!stream) {
        result.warnings.push_back("Failed reading DAT file into memory for probing.");
        return hdr;
    }

    DatWire::SpanByteSource hr{bytes, 0u};
    DatWire::DatHeader wire_hdr;
    if (!DatWire::readHeader(hr, wire_hdr)) {
        result.warnings.push_back("Could not read 12-byte DAT header.");
        return hdr;
    }
    hdr.header_valid = true;
    hdr.signature = wire_hdr.signature;
    hdr.max_item_id = wire_hdr.max_item_id;
    hdr.max_outfit_id = wire_hdr.max_outfit_id;
    hdr.max_effect_id = wire_hdr.max_effect_id;
    hdr.max_missile_id = wire_hdr.max_missile_id;

    std::vector<DatProbeCandidate> valid_candidates;
    auto add = [&](const DatProbeCandidate& c) {
        for (const auto& e : valid_candidates) {
            if (e.generation == c.generation && e.format == c.format &&
                e.extended == c.extended && e.frame_durations == c.frame_durations &&
                e.frame_groups == c.frame_groups) {
                return;
            }
        }
        valid_candidates.push_back(c);
    };

    struct ProbeSpec {
        uint8_t gen;
        bool ext;
        bool dur;
        bool grp;
    };
    static constexpr std::array<ProbeSpec, 12> kCanonical{{
        {1, false, false, false}, {2, false, false, false}, {3, false, false, false},
        {4, false, false, false}, {5, false, false, false}, {5, true,  false, false},
        {6, false, false, false}, {6, false, true,  false}, {6, false, true,  true},
        {6, true,  false, false}, {6, true,  true,  false}, {6, true,  true,  true},
    }};

    auto run_pass = [&](bool allow_empty) {
        if (dat_signature != 0u) {
            for (const auto& h : hints) {
                if (h.dat_signature != dat_signature) continue;
                const auto [gen, fmt] = resolveHintGenFormat(h);
                if (gen == 0u) continue;
                if (auto c = tryProbeDatInMemory(bytes, hdr, gen, fmt, h.extended,
                                                 h.frame_durations, h.frame_groups, allow_empty)) {
                    add(*c);
                }
            }
        }
        if (otfi_hint.extended || otfi_hint.frame_durations || otfi_hint.frame_groups) {
            const bool ext = otfi_hint.extended.value_or(false);
            const bool dur = otfi_hint.frame_durations.value_or(false);
            const bool grp = otfi_hint.frame_groups.value_or(false);
            for (uint8_t gen = 1u; gen <= 6u; ++gen) {
                const auto fmt = Domain::datFormatForGenerationFlags(
                    gen,
                    {.extended = ext,
                     .frame_durations = dur,
                     .frame_groups = grp});
                if (auto c = tryProbeDatInMemory(bytes, hdr, gen, fmt, ext, dur, grp, allow_empty)) {
                    add(*c);
                }
            }
        }
        if (std::any_of(valid_candidates.begin(), valid_candidates.end(),
                        [](const auto& c) { return c.warning_signals == 0u; })) {
            return;
        }
        for (const auto& s : kCanonical) {
            const auto fmt = Domain::datFormatForGenerationFlags(
                s.gen,
                {.extended = s.ext,
                 .frame_durations = s.dur,
                 .frame_groups = s.grp});
            if (auto c = tryProbeDatInMemory(bytes, hdr, s.gen, fmt, s.ext, s.dur, s.grp, allow_empty)) {
                add(*c);
            }
        }
        if (valid_candidates.empty()) {
            for (uint8_t gen = 1u; gen <= 6u; ++gen) {
                for (bool ext : {false, true}) {
                    for (bool dur : {false, true}) {
                        for (bool grp : {false, true}) {
                            const auto fmt = Domain::datFormatForGenerationFlags(
                                gen,
                                {.extended = ext,
                                 .frame_durations = dur,
                                 .frame_groups = grp});
                            if (auto c = tryProbeDatInMemory(bytes, hdr, gen, fmt, ext, dur, grp, allow_empty)) {
                                add(*c);
                            }
                        }
                    }
                }
            }
        }
    };

    run_pass(false);
    if (valid_candidates.empty()) {
        run_pass(true);
    }
    if (valid_candidates.empty()) {
        result.warnings.push_back("DAT probing could not determine features.");
        return hdr;
    }

    const size_t min_w = std::min_element(
        valid_candidates.begin(), valid_candidates.end(),
        [](const auto& a, const auto& b) { return a.warning_signals < b.warning_signals; })->warning_signals;

    std::vector<DatProbeCandidate> clean;
    for (const auto& c : valid_candidates) {
        if (c.warning_signals == min_w) {
            clean.push_back(c);
        }
    }

    const auto& f = clean.front();
    auto unanimous = [&](auto proj) {
        return std::all_of(clean.begin(), clean.end(), [&](const auto& c) { return proj(c) == proj(f); });
    };
    if (unanimous([](const auto& c) { return c.format; })) result.dat_format = f.format;
    if (unanimous([](const auto& c) { return c.extended; })) result.extended = f.extended;
    if (unanimous([](const auto& c) { return c.frame_durations; })) result.frame_durations = f.frame_durations;
    if (unanimous([](const auto& c) { return c.frame_groups; })) result.frame_groups = f.frame_groups;

    spdlog::info("DAT consensus probe: {} candidate(s), {} clean (extended={}, durations={}, groups={})",
                 valid_candidates.size(), clean.size(),
                 result.extended ? (*result.extended ? "true" : "false") : "ambiguous",
                 result.frame_durations ? (*result.frame_durations ? "true" : "false") : "ambiguous",
                 result.frame_groups ? (*result.frame_groups ? "true" : "false") : "ambiguous");
    return hdr;
}

} // namespace MapEditor::IO
