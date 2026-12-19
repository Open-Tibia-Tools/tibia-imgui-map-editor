#include "IO/OtfiReader.h"

#include <cctype>
#include <charconv>
#include <fstream>
#include <system_error>

namespace MapEditor {
namespace IO {

namespace {

constexpr uintmax_t kMaxOtfiFileBytes = 1024u * 1024u;

[[nodiscard]] std::string_view trimRightAscii(std::string_view sv) noexcept {
  while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) {
    sv.remove_suffix(1);
  }
  return sv;
}

[[nodiscard]] std::string_view trimAscii(std::string_view sv) noexcept {
  while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r')) {
    sv.remove_prefix(1);
  }
  return trimRightAscii(sv);
}

[[nodiscard]] std::string_view stripMatchingQuotes(std::string_view sv) noexcept {
  if (sv.size() >= 2 &&
      ((sv.front() == '"' && sv.back() == '"') ||
       (sv.front() == '\'' && sv.back() == '\''))) {
    sv.remove_prefix(1);
    sv.remove_suffix(1);
  }
  return sv;
}

[[nodiscard]] bool equalsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t i = 0; i < a.size(); ++i) {
    const auto ca = static_cast<unsigned char>(a[i]);
    const auto cb = static_cast<unsigned char>(b[i]);
    if (std::tolower(ca) != std::tolower(cb)) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] std::optional<bool> parseOtfiBool(std::string_view val) noexcept {
  if (val.empty() || val == "~") {
    return false;
  }
  if (equalsIgnoreCaseAscii(val, "true") || val == "1") {
    return true;
  }
  if (equalsIgnoreCaseAscii(val, "false") || val == "0") {
    return false;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<uint32_t> parseOtfiUint32(std::string_view val) noexcept {
  if (val.empty() || val == "~") {
    return 0u;
  }
  uint32_t parsed = 0;
  const char *begin = val.data();
  const char *end = begin + val.size();
  const auto [ptr, ec] = std::from_chars(begin, end, parsed, 10);
  if (ec != std::errc{} || ptr != end) {
    return std::nullopt;
  }
  return parsed;
}

} // namespace

std::optional<OtfiMetadata> OtfiReader::parse(std::string_view text,
                                              const std::filesystem::path &source_path) {
  if (text.size() >= 3 &&
      static_cast<unsigned char>(text[0]) == 0xEF &&
      static_cast<unsigned char>(text[1]) == 0xBB &&
      static_cast<unsigned char>(text[2]) == 0xBF) {
    text.remove_prefix(3);
  }

  OtfiMetadata meta;
  meta.source_path = source_path;

  bool found_dat_spr = false;
  bool in_dat_spr = false;
  bool seen_any_root = false;
  std::optional<size_t> child_indent;

  size_t pos = 0;
  while (pos <= text.size()) {
    const size_t nl = text.find('\n', pos);
    const std::string_view raw_line =
        (nl == std::string_view::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
    pos = (nl == std::string_view::npos) ? (text.size() + 1) : (nl + 1);

    std::string_view line = raw_line;
    if (!line.empty() && line.back() == '\r') {
      line.remove_suffix(1);
    }

    size_t indent = 0;
    bool has_tab_indent = false;
    while (indent < line.size() && (line[indent] == ' ' || line[indent] == '\t')) {
      if (line[indent] == '\t') {
        has_tab_indent = true;
      }
      ++indent;
    }

    const std::string_view trimmed = trimAscii(line.substr(indent));
    if (trimmed.empty() || trimmed.starts_with("//") || trimmed.starts_with('#')) {
      continue;
    }
    if (has_tab_indent) {
      return std::nullopt;
    }

    if (indent == 0) {
      in_dat_spr = false;
      child_indent.reset();
      seen_any_root = true;

      const size_t colon = trimmed.find(':');
      if (colon == std::string_view::npos) {
        if (trimmed == "DatSpr") {
          found_dat_spr = true;
          in_dat_spr = true;
        }
      } else {
        const std::string_view root_tag = trimAscii(trimmed.substr(0, colon));
        const std::string_view root_val = trimAscii(trimmed.substr(colon + 1));
        if (root_tag == "DatSpr") {
          if (!root_val.empty()) {
            return std::nullopt;
          }
          found_dat_spr = true;
          in_dat_spr = true;
        }
      }
      continue;
    }

    if (!in_dat_spr) {
      if (!seen_any_root) {
        return std::nullopt;
      }
      continue;
    }

    if (!child_indent.has_value()) {
      child_indent = indent;
    } else if (indent < *child_indent) {
      return std::nullopt;
    } else if (indent > *child_indent) {
      continue;
    }

    const size_t colon = trimmed.find(':');
    if (colon == std::string_view::npos) {
      continue;
    }

    const std::string_view key = trimAscii(trimmed.substr(0, colon));
    const std::string_view val = stripMatchingQuotes(trimAscii(trimmed.substr(colon + 1)));
    if (key.empty()) {
      return std::nullopt;
    }

    if (key == "extended") {
      const auto b = parseOtfiBool(val);
      if (!b.has_value()) {
        return std::nullopt;
      }
      meta.extended = *b;
    } else if (key == "transparency") {
      const auto b = parseOtfiBool(val);
      if (!b.has_value()) {
        return std::nullopt;
      }
      meta.transparency = *b;
    } else if (key == "frame-durations") {
      const auto b = parseOtfiBool(val);
      if (!b.has_value()) {
        return std::nullopt;
      }
      meta.frame_durations = *b;
    } else if (key == "frame-groups") {
      const auto b = parseOtfiBool(val);
      if (!b.has_value()) {
        return std::nullopt;
      }
      meta.frame_groups = *b;
    } else if (key == "metadata-file") {
      if (!val.empty() && val != "~") {
        meta.metadata_file = std::string(val);
      } else {
        meta.metadata_file.reset();
      }
    } else if (key == "sprites-file") {
      if (!val.empty() && val != "~") {
        meta.sprites_file = std::string(val);
      } else {
        meta.sprites_file.reset();
      }
    } else if (key == "sprite-size") {
      const auto u = parseOtfiUint32(val);
      if (!u.has_value()) {
        return std::nullopt;
      }
      if (!val.empty() && val != "~" && *u != 0u) {
        meta.sprite_size = *u;
      }
    } else if (key == "sprite-data-size") {
      const auto u = parseOtfiUint32(val);
      if (!u.has_value()) {
        return std::nullopt;
      }
      if (!val.empty() && val != "~" && *u != 0u) {
        meta.sprite_data_size = *u;
      }
    }
  }

  if (!found_dat_spr) {
    return std::nullopt;
  }
  return meta;
}

std::optional<OtfiMetadata> OtfiReader::loadFromFile(const std::filesystem::path &otfi_path) {
  if (otfi_path.empty()) {
    return std::nullopt;
  }
  std::error_code ec;
  if (!std::filesystem::is_regular_file(otfi_path, ec)) {
    return std::nullopt;
  }
  const uintmax_t file_size = std::filesystem::file_size(otfi_path, ec);
  if (ec || file_size > kMaxOtfiFileBytes) {
    return std::nullopt;
  }

  std::ifstream stream(otfi_path, std::ios::in | std::ios::binary);
  if (!stream.is_open()) {
    return std::nullopt;
  }

  std::string content(static_cast<size_t>(file_size), '\0');
  if (file_size > 0u) {
    stream.read(content.data(), static_cast<std::streamsize>(file_size));
    if (!stream.good() && static_cast<size_t>(stream.gcount()) != static_cast<size_t>(file_size)) {
      return std::nullopt;
    }
  }

  return parse(content, otfi_path);
}

std::filesystem::path OtfiReader::resolveSiblingPath(const std::filesystem::path &dat_path) {
  if (dat_path.empty()) {
    return {};
  }
  std::filesystem::path otfi_path = dat_path;
  otfi_path.replace_extension(".otfi");
  return otfi_path;
}

} // namespace IO
} // namespace MapEditor
