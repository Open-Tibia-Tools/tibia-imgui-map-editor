#include "IO/VisualIndexCacheCodec.h"

#include "Utils/PathUtf8.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <spdlog/spdlog.h>

namespace MapEditor::IO {
namespace {

constexpr std::array<uint8_t, 4> kMagic{'T', 'M', 'E', 'V'};
constexpr size_t kHeaderBytes = 32u;
constexpr uint32_t kMaxItemCount = 262144u;
constexpr uint32_t kMaxPackedMaskWords = 65536u;
constexpr uintmax_t kMaxCacheFileBytes = 256ull * 1024ull * 1024ull;

constexpr uint8_t kFlagOpaque = 1u << 0u;
constexpr uint8_t kFlagLight = 1u << 1u;
constexpr uint8_t kFlagAnimated = 1u << 2u;
constexpr uint8_t kFlagAllMask = kFlagOpaque | kFlagLight | kFlagAnimated;

constexpr uint64_t kFnvOffsetBasis = 14695981039346656037ULL;
constexpr uint64_t kFnvPrime = 1099511628211ULL;

constexpr std::string_view kCacheReadmeContent =
    "# Visual Similarity Cache\n"
    "\n"
    "This directory stores automatically generated binary index files "
    "(`visual_index_<16-hex-fingerprint>.bin`) used by the **Advanced Replace "
    "Tool** and **Find Similar Items** engine to accelerate sprite similarity "
    "lookups on startup.\n"
    "\n"
    "- **Keyed by asset content hash**, never by client name or version string: "
    "editing or swapping `.spr`, `.dat`, `.otb`/`.srv`, or Tibia 12+ "
    "`catalog-content.json` / sprite sheets automatically produces a new 64-bit "
    "fingerprint and rebuilds the cache cleanly.\n"
    "- **Self-validating binary format**: each file carries a `TMEV` header, "
    "schema version, scorer flags, asset fingerprint, and a 64-bit FNV-1a "
    "payload checksum. Corrupt or incompatible files are ignored and rebuilt "
    "automatically.\n"
    "- **Safe to delete at any time**: removing files in this directory never "
    "affects maps, client assets, or saved replace rules (`replace_rules.toml`). "
    "The editor will simply regenerate the index in the background on next use.\n";

[[nodiscard]] uint64_t computeFnv1a64(std::span<const uint8_t> bytes) noexcept {
    uint64_t hash = kFnvOffsetBasis;
    for (const uint8_t byte : bytes) {
        hash ^= static_cast<uint64_t>(byte);
        hash *= kFnvPrime;
    }
    return hash;
}

[[nodiscard]] constexpr size_t expectedPackedMaskWords(uint16_t width,
                                                       uint16_t height) noexcept {
    const uint64_t pixels =
        static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    return static_cast<size_t>((pixels + 63u) / 64u);
}

void appendU8(std::vector<uint8_t>& out, uint8_t v) {
    out.push_back(v);
}

void appendU16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
}

void appendU32(std::vector<uint8_t>& out, uint32_t v) {
    for (unsigned shift = 0u; shift < 32u; shift += 8u) {
        out.push_back(static_cast<uint8_t>((v >> shift) & 0xFFu));
    }
}

void appendU64(std::vector<uint8_t>& out, uint64_t v) {
    for (unsigned shift = 0u; shift < 64u; shift += 8u) {
        out.push_back(static_cast<uint8_t>((v >> shift) & 0xFFu));
    }
}

class ByteReader {
public:
    explicit ByteReader(std::span<const uint8_t> data) noexcept : data_(data) {}

    [[nodiscard]] size_t remaining() const noexcept {
        return data_.size() - pos_;
    }

    [[nodiscard]] bool readU8(uint8_t& out) noexcept {
        if (remaining() < 1u) {
            return false;
        }
        out = data_[pos_++];
        return true;
    }

    [[nodiscard]] bool readU16(uint16_t& out) noexcept {
        if (remaining() < 2u) {
            return false;
        }
        out = static_cast<uint16_t>(data_[pos_]) |
              static_cast<uint16_t>(static_cast<uint16_t>(data_[pos_ + 1u]) << 8u);
        pos_ += 2u;
        return true;
    }

    [[nodiscard]] bool readU32(uint32_t& out) noexcept {
        if (remaining() < 4u) {
            return false;
        }
        uint32_t v = 0u;
        for (unsigned i = 0u; i < 4u; ++i) {
            v |= static_cast<uint32_t>(data_[pos_ + i]) << (i * 8u);
        }
        pos_ += 4u;
        out = v;
        return true;
    }

    [[nodiscard]] bool readU64(uint64_t& out) noexcept {
        if (remaining() < 8u) {
            return false;
        }
        uint64_t v = 0u;
        for (unsigned i = 0u; i < 8u; ++i) {
            v |= static_cast<uint64_t>(data_[pos_ + i]) << (i * 8u);
        }
        pos_ += 8u;
        out = v;
        return true;
    }

    [[nodiscard]] bool readBytes(std::span<uint8_t> dst) noexcept {
        if (remaining() < dst.size()) {
            return false;
        }
        for (size_t i = 0u; i < dst.size(); ++i) {
            dst[i] = data_[pos_ + i];
        }
        pos_ += dst.size();
        return true;
    }

private:
    std::span<const uint8_t> data_;
    size_t pos_ = 0u;
};

bool serializeEntry(const Domain::Replace::VisualIndexEntrySnapshot& entry,
                    std::vector<uint8_t>& out) {
    if (entry.width == 0u || entry.height == 0u ||
        entry.tile_width == 0u || entry.tile_height == 0u) {
        return false;
    }
    const size_t mask_words = expectedPackedMaskWords(entry.width, entry.height);
    if (entry.packed_mask.size() != mask_words ||
        mask_words > kMaxPackedMaskWords) {
        return false;
    }
    if (entry.oklab_bin_count > Domain::Replace::kVisualIndexSparseOklabBins) {
        return false;
    }
    if (!std::isfinite(entry.fill_ratio) ||
        entry.fill_ratio < 0.0f || entry.fill_ratio > 1.0f) {
        return false;
    }

    const uint8_t bit_flags =
        (entry.is_opaque ? kFlagOpaque : uint8_t{0u}) |
        (entry.has_light ? kFlagLight : uint8_t{0u}) |
        (entry.is_animated ? kFlagAnimated : uint8_t{0u});

    appendU16(out, entry.item_id);
    appendU16(out, entry.width);
    appendU16(out, entry.height);
    appendU8(out, bit_flags);
    appendU8(out, entry.tile_width);
    appendU8(out, entry.tile_height);
    appendU8(out, entry.oklab_bin_count);
    appendU16(out, entry.draw_height);
    appendU64(out, entry.a_hash);
    appendU64(out, entry.d_hash);
    appendU32(out, entry.true_pixels);
    appendU32(out, std::bit_cast<uint32_t>(entry.fill_ratio));

    for (const uint64_t word : entry.canonical_mask_32x32) {
        appendU64(out, word);
    }

    for (const uint64_t word : entry.tight_mask_16x16) {
        appendU64(out, word);
    }

    const auto& sd = entry.shape_desc;
    appendU8(out, static_cast<uint8_t>(sd.sym_mcc));
    appendU8(out, static_cast<uint8_t>(sd.interior_sym));
    appendU8(out, sd.dark_outline_ratio);
    appendU8(out, sd.bbox_fill);
    appendU16(out, sd.seamless_edge_nsew);
    appendU8(out, sd.elongation);
    appendU8(out, sd.orientation_bin);
    appendU8(out, sd.bbox_x0);
    appendU8(out, sd.bbox_y0);
    appendU8(out, sd.bbox_w);
    appendU8(out, sd.bbox_h);
    for (const uint8_t b : sd.reserved) {
        appendU8(out, b);
    }

    // Schema v2 32x32 mask deduplication: omit packed_mask when bit-identical
    // to canonical_mask_32x32 (reconstructed seamlessly on load for ReduxClassic).
    const bool dedup_32x32 =
        entry.width == 32u && entry.height == 32u &&
        entry.packed_mask.size() == Domain::Replace::kCanonicalMaskWords &&
        std::equal(entry.packed_mask.begin(), entry.packed_mask.end(),
                   entry.canonical_mask_32x32.begin());
    if (dedup_32x32) {
        appendU32(out, 0u);
    } else {
        appendU32(out, static_cast<uint32_t>(mask_words));
        for (const uint64_t word : entry.packed_mask) {
            appendU64(out, word);
        }
    }

    for (size_t i = 0u; i < entry.oklab_bin_count; ++i) {
        appendU16(out, entry.oklab_bins[i].first);
        appendU16(out, entry.oklab_bins[i].second);
    }

    return true;
}

bool deserializeEntry(ByteReader& reader,
                      Domain::Replace::VisualIndexEntrySnapshot& entry) {
    uint8_t bit_flags = 0u;
    uint32_t fill_bits = 0u;
    uint32_t mask_words = 0u;

    if (!reader.readU16(entry.item_id) ||
        !reader.readU16(entry.width) ||
        !reader.readU16(entry.height) ||
        !reader.readU8(bit_flags) ||
        !reader.readU8(entry.tile_width) ||
        !reader.readU8(entry.tile_height) ||
        !reader.readU8(entry.oklab_bin_count) ||
        !reader.readU16(entry.draw_height) ||
        !reader.readU64(entry.a_hash) ||
        !reader.readU64(entry.d_hash) ||
        !reader.readU32(entry.true_pixels) ||
        !reader.readU32(fill_bits)) {
        return false;
    }

    if ((bit_flags & ~kFlagAllMask) != 0u ||
        entry.width == 0u || entry.height == 0u ||
        entry.tile_width == 0u || entry.tile_height == 0u ||
        entry.oklab_bin_count > Domain::Replace::kVisualIndexSparseOklabBins) {
        return false;
    }

    entry.is_opaque = (bit_flags & kFlagOpaque) != 0u;
    entry.has_light = (bit_flags & kFlagLight) != 0u;
    entry.is_animated = (bit_flags & kFlagAnimated) != 0u;
    entry.fill_ratio = std::bit_cast<float>(fill_bits);
    if (!std::isfinite(entry.fill_ratio) ||
        entry.fill_ratio < 0.0f || entry.fill_ratio > 1.0f) {
        return false;
    }

    const uint64_t total_pixels =
        static_cast<uint64_t>(entry.width) * static_cast<uint64_t>(entry.height);
    if (static_cast<uint64_t>(entry.true_pixels) > total_pixels) {
        return false;
    }

    for (uint64_t& word : entry.canonical_mask_32x32) {
        if (!reader.readU64(word)) {
            return false;
        }
    }

    for (uint64_t& word : entry.tight_mask_16x16) {
        if (!reader.readU64(word)) {
            return false;
        }
    }

    {
        auto& sd = entry.shape_desc;
        uint8_t sym_raw = 0u;
        uint8_t int_sym_raw = 0u;
        if (!reader.readU8(sym_raw) ||
            !reader.readU8(int_sym_raw) ||
            !reader.readU8(sd.dark_outline_ratio) ||
            !reader.readU8(sd.bbox_fill) ||
            !reader.readU16(sd.seamless_edge_nsew) ||
            !reader.readU8(sd.elongation) ||
            !reader.readU8(sd.orientation_bin) ||
            !reader.readU8(sd.bbox_x0) ||
            !reader.readU8(sd.bbox_y0) ||
            !reader.readU8(sd.bbox_w) ||
            !reader.readU8(sd.bbox_h) ||
            !reader.readBytes(sd.reserved)) {
            return false;
        }
        sd.sym_mcc = static_cast<int8_t>(sym_raw);
        sd.interior_sym = static_cast<int8_t>(int_sym_raw);
        if (sd.bbox_x0 > 32u || sd.bbox_y0 > 32u ||
            sd.bbox_w > 32u || sd.bbox_h > 32u) {
            return false;
        }
    }

    if (!reader.readU32(mask_words)) {
        return false;
    }
    const size_t expected_words =
        expectedPackedMaskWords(entry.width, entry.height);
    if (mask_words == 0u && entry.width == 32u && entry.height == 32u) {
        entry.packed_mask.assign(entry.canonical_mask_32x32.begin(),
                                 entry.canonical_mask_32x32.end());
    } else {
        if (mask_words != expected_words || mask_words > kMaxPackedMaskWords ||
            reader.remaining() < static_cast<size_t>(mask_words) * 8u) {
            return false;
        }
        entry.packed_mask.resize(mask_words);
        for (uint64_t& word : entry.packed_mask) {
            if (!reader.readU64(word)) {
                return false;
            }
        }
    }

    if (reader.remaining() < static_cast<size_t>(entry.oklab_bin_count) * 4u) {
        return false;
    }
    entry.oklab_bins.fill({0u, 0u});
    for (size_t i = 0u; i < entry.oklab_bin_count; ++i) {
        uint16_t bin = 0u;
        uint16_t weight = 0u;
        if (!reader.readU16(bin) || !reader.readU16(weight)) {
            return false;
        }
        entry.oklab_bins[i] = {bin, weight};
    }

    return true;
}

} // namespace

std::filesystem::path
VisualIndexCacheCodec::cacheFilePathForFingerprint(
    const std::filesystem::path& cache_dir,
    uint64_t content_fingerprint) {
    if (cache_dir.empty()) {
        return {};
    }
    return cache_dir /
           Utils::toUtf8Path(
               std::format("visual_index_{:016x}.bin", content_fingerprint));
}

std::optional<Domain::Replace::VisualIndexSnapshot>
VisualIndexCacheCodec::loadFromFile(const std::filesystem::path& path,
                                    uint64_t expected_fingerprint,
                                    uint32_t expected_scorer_flags) {
    if (path.empty()) {
        return std::nullopt;
    }

    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
        return std::nullopt;
    }
    const uintmax_t file_size = std::filesystem::file_size(path, ec);
    if (ec || file_size < kHeaderBytes || file_size > kMaxCacheFileBytes) {
        return std::nullopt;
    }

    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return std::nullopt;
    }

    std::vector<uint8_t> raw(static_cast<size_t>(file_size));
    in.read(reinterpret_cast<char*>(raw.data()),
            static_cast<std::streamsize>(raw.size()));
    if (!in || in.gcount() != static_cast<std::streamsize>(raw.size())) {
        return std::nullopt;
    }

    ByteReader reader(raw);
    std::array<uint8_t, 4> magic{};
    Domain::Replace::VisualIndexCacheHeader header{};
    if (!reader.readBytes(magic) ||
        !reader.readU32(header.schema_version) ||
        !reader.readU32(header.scorer_flags) ||
        !reader.readU64(header.content_fingerprint) ||
        !reader.readU32(header.item_count) ||
        !reader.readU64(header.payload_checksum)) {
        return std::nullopt;
    }

    if (magic != kMagic ||
        header.schema_version != Domain::Replace::kVisualIndexCacheSchemaVersion ||
        header.scorer_flags != expected_scorer_flags ||
        header.content_fingerprint != expected_fingerprint ||
        header.item_count > kMaxItemCount) {
        spdlog::debug(
            "[VisualIndexCacheCodec] Cache header mismatch for '{}'",
            Utils::fromUtf8Path(path));
        return std::nullopt;
    }

    const std::span<const uint8_t> payload(raw.data() + kHeaderBytes,
                                           raw.size() - kHeaderBytes);
    const uint64_t computed_checksum = computeFnv1a64(payload);
    if (computed_checksum != header.payload_checksum) {
        spdlog::debug(
            "[VisualIndexCacheCodec] Payload checksum mismatch for '{}'",
            Utils::fromUtf8Path(path));
        return std::nullopt;
    }

    Domain::Replace::VisualIndexSnapshot snapshot;
    snapshot.header = header;
    snapshot.entries.reserve(header.item_count);

    for (uint32_t i = 0u; i < header.item_count; ++i) {
        Domain::Replace::VisualIndexEntrySnapshot entry;
        if (!deserializeEntry(reader, entry)) {
            spdlog::debug(
                "[VisualIndexCacheCodec] Corrupt entry {} in '{}'",
                i, Utils::fromUtf8Path(path));
            return std::nullopt;
        }
        snapshot.entries.push_back(std::move(entry));
    }

    if (reader.remaining() != 0u) {
        spdlog::debug(
            "[VisualIndexCacheCodec] Trailing bytes ({}) in '{}'",
            reader.remaining(), Utils::fromUtf8Path(path));
        return std::nullopt;
    }

    return snapshot;
}

AtomicWriteResult
VisualIndexCacheCodec::saveToFile(
    const std::filesystem::path& path,
    const Domain::Replace::VisualIndexSnapshot& snapshot) {
    if (path.empty()) {
        return {false, "Visual index cache path is empty"};
    }
    if (snapshot.entries.size() > kMaxItemCount) {
        return {false, "Visual index entry count exceeds format limit"};
    }

    std::vector<uint8_t> payload;
    payload.reserve(snapshot.entries.size() * 256u);
    for (const auto& entry : snapshot.entries) {
        if (!serializeEntry(entry, payload)) {
            return {false, "Invalid visual index entry for item " +
                               std::to_string(entry.item_id)};
        }
    }

    const uint64_t checksum = computeFnv1a64(payload);
    const uint32_t item_count = static_cast<uint32_t>(snapshot.entries.size());

    std::vector<uint8_t> file_bytes;
    file_bytes.reserve(kHeaderBytes + payload.size());
    file_bytes.insert(file_bytes.end(), kMagic.begin(), kMagic.end());
    appendU32(file_bytes, Domain::Replace::kVisualIndexCacheSchemaVersion);
    appendU32(file_bytes, snapshot.header.scorer_flags);
    appendU64(file_bytes, snapshot.header.content_fingerprint);
    appendU32(file_bytes, item_count);
    appendU64(file_bytes, checksum);
    file_bytes.insert(file_bytes.end(), payload.begin(), payload.end());

    const std::string_view content(
        reinterpret_cast<const char*>(file_bytes.data()), file_bytes.size());
    return writeFileAtomically(path, content, /*create_backup=*/false);
}

bool VisualIndexCacheCodec::ensureCacheReadme(
    const std::filesystem::path& cache_dir) {
    if (cache_dir.empty()) {
        return false;
    }

    const std::filesystem::path readme_path = cache_dir / "README.md";
    std::error_code ec;
    if (std::filesystem::exists(readme_path, ec) && !ec) {
        return true;
    }

    const AtomicWriteResult res =
        writeFileAtomically(readme_path, kCacheReadmeContent,
                            /*create_backup=*/false);
    if (!res.ok) {
        spdlog::warn("[VisualIndexCacheCodec] Failed to write README '{}': {}",
                     Utils::fromUtf8Path(readme_path), res.error);
        return false;
    }
    return true;
}

} // namespace MapEditor::IO
