#pragma once

#include "Domain/Replace/ReplaceTypes.h"
#include "IO/AtomicFile.h"

#include <cstdint>
#include <filesystem>
#include <optional>

namespace MapEditor::IO {

/**
 * Binary codec for persistent asset-hash-keyed visual similarity index files
 * (`visual_index_<16-hex-fingerprint>.bin`).
 *
 * File layout (all multi-byte integers little-endian):
 *   - 4 bytes : magic `"TMEV"`
 *   - 4 bytes : `schema_version` (`Domain::Replace::kVisualIndexCacheSchemaVersion`)
 *   - 4 bytes : `scorer_flags`
 *   - 8 bytes : `content_fingerprint` (asset-content hash, never client name)
 *   - 4 bytes : `item_count`
 *   - 8 bytes : `payload_checksum` (FNV-1a 64-bit over all payload bytes)
 *   - N bytes : `item_count` compact v2 `VisualIndexEntrySnapshot` records
 *               (includes `tight_mask_16x16` + 16-byte `VisualShapeDescriptors`,
 *               with `32x32` `packed_mask` deduplicated against `canonical_mask_32x32`)
 */
class VisualIndexCacheCodec {
public:
    VisualIndexCacheCodec() = delete;

    [[nodiscard]] static std::filesystem::path
    cacheFilePathForFingerprint(const std::filesystem::path& cache_dir,
                                uint64_t content_fingerprint);

    [[nodiscard]] static std::optional<Domain::Replace::VisualIndexSnapshot>
    loadFromFile(const std::filesystem::path& path,
                 uint64_t expected_fingerprint,
                 uint32_t expected_scorer_flags);

    [[nodiscard]] static AtomicWriteResult
    saveToFile(const std::filesystem::path& path,
               const Domain::Replace::VisualIndexSnapshot& snapshot);

    static bool ensureCacheReadme(const std::filesystem::path& cache_dir);
};

} // namespace MapEditor::IO
