#include "Core/Tooltips/TooltipTextWrap.h"

#include <algorithm>
#include <cmath>

namespace MapEditor::Core::Tooltips {
namespace {

[[nodiscard]] constexpr bool isUtf8Continuation(unsigned char c) noexcept {
  return (c & 0xC0u) == 0x80u;
}

[[nodiscard]] size_t nextCodepointEnd(std::string_view text,
                                      size_t pos) noexcept {
  if (pos >= text.size()) {
    return text.size();
  }
  const auto lead = static_cast<unsigned char>(text[pos]);
  size_t expected = 1u;
  if ((lead & 0xE0u) == 0xC0u) {
    expected = 2u;
  } else if ((lead & 0xF0u) == 0xE0u) {
    expected = 3u;
  } else if ((lead & 0xF8u) == 0xF0u) {
    expected = 4u;
  }
  size_t end = pos + 1u;
  while (end < text.size() && end < pos + expected &&
         isUtf8Continuation(static_cast<unsigned char>(text[end]))) {
    ++end;
  }
  return end;
}

[[nodiscard]] float measureSafe(const TextWidthMeasureFn &fn,
                                std::string_view text) {
  if (text.empty()) {
    return 0.0f;
  }
  if (!fn) {
    size_t cps = 0u;
    for (size_t i = 0u; i < text.size(); i = nextCodepointEnd(text, i)) {
      ++cps;
    }
    return static_cast<float>(cps) * 7.0f;
  }
  const float w = fn(text);
  return std::isfinite(w) ? std::max(0.0f, w) : 0.0f;
}

void pushLine(WrappedTextResult &out, std::string_view line, size_t maxLines) {
  if (out.lines.size() >= maxLines) {
    out.truncated = true;
    return;
  }
  out.lines.push_back(line);
}

void wrapParagraph(std::string_view paragraph, float maxWidth, size_t maxLines,
                   const TextWidthMeasureFn &measureWidth,
                   WrappedTextResult &out) {
  if (paragraph.empty()) {
    pushLine(out, {}, maxLines);
    return;
  }

  size_t cursor = 0u;
  size_t lineStart = 0u;
  size_t lineEnd = 0u;
  bool hasLineContent = false;

  while (cursor < paragraph.size()) {
    if (out.lines.size() >= maxLines) {
      out.truncated = true;
      return;
    }

    size_t wsEnd = cursor;
    while (wsEnd < paragraph.size() && paragraph[wsEnd] == ' ') {
      ++wsEnd;
    }
    if (wsEnd == paragraph.size()) {
      break;
    }

    size_t wordEnd = wsEnd;
    while (wordEnd < paragraph.size() && paragraph[wordEnd] != ' ') {
      wordEnd = nextCodepointEnd(paragraph, wordEnd);
    }

    if (hasLineContent) {
      const std::string_view candidate =
          paragraph.substr(lineStart, wordEnd - lineStart);
      if (measureSafe(measureWidth, candidate) <= maxWidth) {
        lineEnd = wordEnd;
        cursor = wordEnd;
        continue;
      }
      pushLine(out, paragraph.substr(lineStart, lineEnd - lineStart), maxLines);
      hasLineContent = false;
      if (out.lines.size() >= maxLines) {
        out.truncated = true;
        return;
      }
    }

    const std::string_view word = paragraph.substr(wsEnd, wordEnd - wsEnd);
    if (measureSafe(measureWidth, word) <= maxWidth) {
      lineStart = wsEnd;
      lineEnd = wordEnd;
      hasLineContent = true;
      cursor = wordEnd;
      continue;
    }

    // Force-break single overlong word at UTF-8 codepoint boundaries.
    size_t segStart = wsEnd;
    while (segStart < wordEnd) {
      if (out.lines.size() >= maxLines) {
        out.truncated = true;
        return;
      }
      size_t segEnd = nextCodepointEnd(paragraph, segStart);
      while (segEnd < wordEnd) {
        const size_t nextEnd = nextCodepointEnd(paragraph, segEnd);
        if (measureSafe(measureWidth,
                        paragraph.substr(segStart, nextEnd - segStart)) >
            maxWidth) {
          break;
        }
        segEnd = nextEnd;
      }
      if (segEnd == wordEnd) {
        lineStart = segStart;
        lineEnd = segEnd;
        hasLineContent = true;
        break;
      }
      pushLine(out, paragraph.substr(segStart, segEnd - segStart), maxLines);
      segStart = segEnd;
    }
    cursor = wordEnd;
  }

  if (hasLineContent) {
    pushLine(out, paragraph.substr(lineStart, lineEnd - lineStart), maxLines);
  } else if (out.lines.size() < maxLines) {
    // Paragraph consisted solely of spaces.
    pushLine(out, {}, maxLines);
  } else {
    out.truncated = true;
  }
}

} // namespace

void normalizeReadableTextInto(std::string_view raw, std::string &out) {
  out.clear();
  if (raw.empty()) {
    return;
  }
  out.reserve(raw.size());
  for (size_t i = 0u; i < raw.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(raw[i]);
    if (c == '\r') {
      if (i + 1u < raw.size() && raw[i + 1u] == '\n') {
        ++i;
      }
      out.push_back('\n');
    } else if (c == '\n') {
      out.push_back('\n');
    } else if (c == '\t') {
      out.push_back(' ');
    } else if (c < 0x20u || c == 0x7Fu) {
      continue;
    } else {
      out.push_back(static_cast<char>(c));
    }
  }
  while (!out.empty() && out.back() == '\n') {
    out.pop_back();
  }
}

std::string normalizeReadableText(std::string_view raw) {
  std::string out;
  normalizeReadableTextInto(raw, out);
  return out;
}

void wrapTextLinesInto(std::string_view normalizedText, float maxWidth,
                       size_t maxLines, const TextWidthMeasureFn &measureWidth,
                       WrappedTextResult &out) {
  out.lines.clear();
  out.truncated = false;
  if (normalizedText.empty()) {
    return;
  }
  if (maxLines == 0u) {
    out.truncated = true;
    return;
  }
  const float safeWidth =
      (std::isfinite(maxWidth) && maxWidth > 1.0f) ? maxWidth : 1.0f;

  size_t paraStart = 0u;
  while (paraStart <= normalizedText.size()) {
    const size_t nl = normalizedText.find('\n', paraStart);
    const bool hasMore = (nl != std::string_view::npos);
    const std::string_view para =
        hasMore ? normalizedText.substr(paraStart, nl - paraStart)
                : normalizedText.substr(paraStart);
    wrapParagraph(para, safeWidth, maxLines, measureWidth, out);
    if (out.truncated) {
      return;
    }
    if (!hasMore) {
      break;
    }
    paraStart = nl + 1u;
  }
}

WrappedTextResult wrapTextLines(std::string_view normalizedText, float maxWidth,
                                size_t maxLines,
                                const TextWidthMeasureFn &measureWidth) {
  WrappedTextResult out;
  wrapTextLinesInto(normalizedText, maxWidth, maxLines, measureWidth, out);
  return out;
}

} // namespace MapEditor::Core::Tooltips
