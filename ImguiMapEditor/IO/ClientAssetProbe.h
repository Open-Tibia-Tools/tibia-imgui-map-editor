#pragma once

#include "Domain/ClientVersionTypes.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>

namespace MapEditor::IO {

struct SprProbeSummary {
    bool header_valid = false;
    bool extended = false;
    bool extended_ambiguous = false;
    bool transparency = false;
    bool transparency_ambiguous = false;
    bool monotonic = true;
    uint32_t sprite_count = 0;
    size_t non_empty_sprites = 0;
    size_t sampled_pixel_sprites = 0;
    size_t opaque_matches = 0;
    size_t alpha_matches = 0;
};

struct DatProbeSummary {
    bool header_valid = false;
    uint32_t signature = 0;
    uint16_t max_item_id = 0;
    uint16_t max_outfit_id = 0;
    uint16_t max_effect_id = 0;
    uint16_t max_missile_id = 0;
};

struct OtfiFeatureHint {
    std::optional<bool> extended;
    std::optional<bool> frame_durations;
    std::optional<bool> frame_groups;
};

struct DatProbeHint {
    uint32_t version = 0;
    uint32_t dat_signature = 0;
    Domain::DatFormat dat_format = Domain::DatFormat::Unknown;
    bool extended = false;
    bool frame_durations = false;
    bool frame_groups = false;
};

/**
 * Read the leading little-endian 32-bit signature from a binary client file
 * (.dat / .spr). Returns std::nullopt on I/O failure and populates error_out.
 */
[[nodiscard]] std::optional<uint32_t> readU32Header(
    const std::filesystem::path& path,
    std::string* error_out = nullptr);

/**
 * Probe a Tibia .spr file to infer extended (32-bit) sprite indexing and
 * alpha-channel transparency using shared SprBinary parsing primitives.
 */
[[nodiscard]] SprProbeSummary probeSprFile(const std::filesystem::path& spr_path);

/**
 * Probe a Tibia .dat file across candidate generations/feature flags using
 * shared DatWire parsing primitives to reach consensus on DatFormat and flags.
 */
[[nodiscard]] DatProbeSummary probeDatConsensus(
    const std::filesystem::path& dat_path,
    uint32_t dat_signature,
    std::span<const DatProbeHint> hints,
    const OtfiFeatureHint& otfi_hint,
    Domain::ClientAssetDetectionResult& result);

} // namespace MapEditor::IO
