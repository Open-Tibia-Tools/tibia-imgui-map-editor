#include "OtbmReader.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <spdlog/spdlog.h>

#include "IO/Compression/GzipCodec.h"
#include "IO/Otbm/OtbmFastMetaParser.h"
#include "IO/Otbm/OtbmFastReader.h"
#include "Utils/PathUtf8.h"

namespace MapEditor::IO {

namespace {

constexpr size_t kHeaderPeekInitialBytes = 64 * 1024;
constexpr size_t kHeaderPeekMaxBytes = 16 * 1024 * 1024;

struct FileCloser {
  void operator()(std::FILE *f) const noexcept {
    if (f) {
      std::fclose(f);
    }
  }
};
using ScopedFile = std::unique_ptr<std::FILE, FileCloser>;

bool readFilePrefix(const std::filesystem::path &path, size_t max_bytes,
                    std::vector<uint8_t> &out, bool &out_has_more,
                    std::string &error) {
  out_has_more = false;
  std::error_code ec;
  const uintmax_t fsize = std::filesystem::file_size(path, ec);
  if (ec) {
    error = "Failed to open file: " + Utils::formatErrorCode(ec);
    return false;
  }

  std::FILE *raw_file = nullptr;
#ifdef _WIN32
  if (_wfopen_s(&raw_file, path.c_str(), L"rb") != 0) {
    raw_file = nullptr;
  }
#else
  raw_file = std::fopen(path.c_str(), "rb");
#endif
  ScopedFile file(raw_file);
  if (!file) {
    error = "Failed to open file: " + Utils::fromUtf8Path(path);
    return false;
  }

  const size_t to_read =
      static_cast<size_t>(std::min<uintmax_t>(fsize, max_bytes));
  out.resize(to_read);
  if (to_read > 0u) {
    const size_t got = std::fread(out.data(), 1, to_read, file.get());
    if (got != to_read) {
      error = "Failed to read OTBM header bytes";
      return false;
    }
  }
  out_has_more = (fsize > to_read);
  return true;
}

bool parseHeaderFromBytes(const std::vector<uint8_t> &bytes,
                          bool is_compressed, OtbmResult &result,
                          bool &out_truncated) {
  out_truncated = false;
  result.is_compressed = is_compressed;
  result.version.is_compressed = is_compressed;

  if (bytes.size() < 4u) {
    result.error = "File too small to be a valid OTBM map";
    return false;
  }
  if (!OtbmFastDetail::isValidOtbmMagicBytes(bytes.data(), bytes.size())) {
    result.error =
        OtbmFastDetail::formatInvalidOtbmMagicError(bytes.data(), bytes.size());
    return false;
  }

  const uint8_t *cur = bytes.data() + 4;
  const uint8_t *end = bytes.data() + bytes.size();
  std::vector<uint8_t> scratch;
  scratch.reserve(512);

  OtbmFastDetail::OtbmHeaderParseOut header_out{
      result.version,  result.spawn_file,   result.monster_file,
      result.npc_file, result.house_file,   result.zone_file,
      result.warnings, result.error,
  };
  if (!OtbmFastDetail::parseOtbmHeaderAndMapData(
          cur, end, scratch, header_out, nullptr, &out_truncated)) {
    return false;
  }

  result.success = true;
  return true;
}

} // namespace

OtbmReadResult OtbmReader::read(const std::filesystem::path &path,
                                const Domain::ItemDefinitionStore *client_data,
                                OtbmProgressCallback progress,
                                const ZoneCodecRegistry *zone_codecs) {
  OtbmReadOptions options;
  options.client_data = client_data;
  options.zone_codecs = zone_codecs;
  options.progress = std::move(progress);
  return OtbmFastReader::read(path, options);
}

OtbmReadResult OtbmReader::read(const std::filesystem::path &path,
                                const OtbmReadOptions &options) {
  return OtbmFastReader::read(path, options);
}

OtbmResult OtbmReader::readHeader(const std::filesystem::path &path) {
  OtbmResult result;
  const bool is_gzip = GzipCodec::isGzipFile(path);

  for (size_t limit = kHeaderPeekInitialBytes; limit <= kHeaderPeekMaxBytes;
       limit *= 4) {
    std::vector<uint8_t> prefix;
    bool has_more = false;
    std::string io_err;
    if (is_gzip) {
      if (!GzipCodec::decompressPrefix(path, limit, prefix, io_err)) {
        result.error = std::move(io_err);
        return result;
      }
      has_more = (prefix.size() >= limit);
    } else if (!readFilePrefix(path, limit, prefix, has_more, io_err)) {
      result.error = std::move(io_err);
      return result;
    }

    OtbmResult attempt;
    bool truncated = false;
    if (parseHeaderFromBytes(prefix, is_gzip, attempt, truncated)) {
      spdlog::info("OtbmReader: {} header read. Version: {}, Size: {}x{}, "
                   "Client: {}.{}",
                   is_gzip ? "Compressed" : "Plain",
                   attempt.version.otbm_version, attempt.version.width,
                   attempt.version.height,
                   attempt.version.client_version_major,
                   attempt.version.client_version_minor);
      return attempt;
    }

    if (truncated && has_more) {
      continue;
    }

    spdlog::error("OtbmReader: {}", attempt.error);
    return attempt;
  }

  result.error = "OTBM header exceeds peek limit";
  return result;
}

} // namespace MapEditor::IO
