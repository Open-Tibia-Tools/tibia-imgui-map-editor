#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Core::Tooltips {

inline constexpr std::string_view kTruncationMarker = "[...]";

using TextWidthMeasureFn = std::function<float(std::string_view text)>;

struct WrappedTextResult {
  std::vector<std::string_view> lines;
  bool truncated = false;
};

// Converts CRLF/CR to LF, replaces tabs with spaces, strips non-printable
// ASCII control characters (except '\n'), and removes trailing newlines.
void normalizeReadableTextInto(std::string_view raw, std::string &out);
[[nodiscard]] std::string normalizeReadableText(std::string_view raw);

// UTF-8-safe word wrapper over already-normalized (LF-only) text.
// Preserves blank lines, never splits multi-byte UTF-8 sequences, force-breaks
// single words wider than maxWidth at codepoint boundaries, and caps output at
// maxLines (setting result.truncated = true if text remains).
void wrapTextLinesInto(std::string_view normalizedText, float maxWidth,
                       size_t maxLines, const TextWidthMeasureFn &measureWidth,
                       WrappedTextResult &out);

[[nodiscard]] WrappedTextResult
wrapTextLines(std::string_view normalizedText, float maxWidth, size_t maxLines,
              const TextWidthMeasureFn &measureWidth);

} // namespace MapEditor::Core::Tooltips
