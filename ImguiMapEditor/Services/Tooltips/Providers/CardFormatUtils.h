#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace MapEditor::Services::Tooltips {

[[nodiscard]] inline std::string sanitizeAsciiLabel(std::string_view raw,
                                                    std::string_view fallback) {
  std::string out;
  out.reserve(raw.size());
  for (const char ch : raw) {
    const auto u = static_cast<unsigned char>(ch);
    if (u >= 32u && u <= 126u) {
      out.push_back(ch);
    }
  }
  while (!out.empty() && out.back() == ' ') {
    out.pop_back();
  }
  size_t start = 0u;
  while (start < out.size() && out[start] == ' ') {
    ++start;
  }
  if (start > 0u) {
    out.erase(0u, start);
  }
  return out.empty() ? std::string(fallback) : out;
}

[[nodiscard]] inline std::string formatUintWithCommas(uint32_t value) {
  const std::string raw = std::to_string(value);
  std::string out;
  out.reserve(raw.size() + raw.size() / 3u);
  const size_t len = raw.size();
  for (size_t i = 0u; i < len; ++i) {
    if (i > 0u && ((len - i) % 3u) == 0u) {
      out.push_back(',');
    }
    out.push_back(raw[i]);
  }
  return out;
}

} // namespace MapEditor::Services::Tooltips
