#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Utils/BrushPreviewResolver.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <format>
#include <limits>

namespace MapEditor::UI {

namespace {

struct QueryToken {
  std::string value;
  bool prefixWildcard = false;
  bool suffixWildcard = false;
  bool numeric = false;
};

[[nodiscard]] int compareAsciiCaseInsensitive(std::string_view a,
                                              std::string_view b) noexcept {
  const size_t minLen = std::min(a.size(), b.size());
  for (size_t i = 0; i < minLen; ++i) {
    const int ca = std::tolower(static_cast<unsigned char>(a[i]));
    const int cb = std::tolower(static_cast<unsigned char>(b[i]));
    if (ca != cb) {
      return ca < cb ? -1 : 1;
    }
  }
  if (a.size() == b.size()) {
    return 0;
  }
  return a.size() < b.size() ? -1 : 1;
}

void splitDisplayLabels(std::string_view displayName, std::string &line1,
                        std::string &line2) {
  line1.clear();
  line2.clear();
  if (displayName.empty()) {
    return;
  }

  if (const size_t dashPos = displayName.find(" - ");
      dashPos != std::string_view::npos) {
    line1 = std::string(trimAsciiWhitespace(displayName.substr(0, dashPos)));
    line2 = std::string(trimAsciiWhitespace(displayName.substr(dashPos + 3)));
    return;
  }

  if (displayName.size() > 10) {
    const size_t mid = displayName.size() / 2;
    size_t bestSpace = std::string_view::npos;
    size_t bestDist = std::numeric_limits<size_t>::max();
    for (size_t i = 1; i + 1 < displayName.size(); ++i) {
      if (displayName[i] == ' ') {
        const size_t dist = i > mid ? (i - mid) : (mid - i);
        if (dist < bestDist) {
          bestDist = dist;
          bestSpace = i;
        }
      }
    }
    if (bestSpace != std::string_view::npos) {
      line1 =
          std::string(trimAsciiWhitespace(displayName.substr(0, bestSpace)));
      line2 =
          std::string(trimAsciiWhitespace(displayName.substr(bestSpace + 1)));
      return;
    }
  }

  line1 = std::string(displayName);
}

[[nodiscard]] std::vector<QueryToken> parseQueryTokens(std::string_view lower) {
  std::vector<QueryToken> tokens;
  size_t cursor = 0;
  while (cursor < lower.size()) {
    while (cursor < lower.size() &&
           std::isspace(static_cast<unsigned char>(lower[cursor])) != 0) {
      ++cursor;
    }
    if (cursor >= lower.size()) {
      break;
    }

    size_t next = cursor;
    while (next < lower.size() &&
           std::isspace(static_cast<unsigned char>(lower[next])) == 0) {
      ++next;
    }

    std::string_view raw = lower.substr(cursor, next - cursor);
    cursor = next;
    if (raw.empty()) {
      continue;
    }

    QueryToken token;
    token.prefixWildcard = raw.starts_with('*');
    token.suffixWildcard = raw.ends_with('*');
    if (token.prefixWildcard) {
      raw.remove_prefix(1);
    }
    if (token.suffixWildcard && !raw.empty()) {
      raw.remove_suffix(1);
    }

    token.value.reserve(raw.size());
    for (const char ch : raw) {
      if (std::isalnum(static_cast<unsigned char>(ch)) != 0) {
        token.value.push_back(ch);
      }
    }

    if (token.value.empty()) {
      continue;
    }

    token.numeric = std::all_of(
        token.value.begin(), token.value.end(),
        [](unsigned char ch) { return std::isdigit(ch) != 0; });
    tokens.push_back(std::move(token));
  }
  return tokens;
}

[[nodiscard]] int scoreTokenMatch(const QueryToken &token,
                                  std::string_view candidate) noexcept {
  if (candidate.empty()) {
    return -1;
  }
  if (candidate == token.value) {
    return 0;
  }
  if (token.prefixWildcard && token.suffixWildcard) {
    if (candidate.find(token.value) != std::string_view::npos) {
      return 30 + static_cast<int>(candidate.size() - token.value.size());
    }
    return -1;
  }
  if (token.suffixWildcard) {
    if (candidate.starts_with(token.value)) {
      return 10 + static_cast<int>(candidate.size() - token.value.size());
    }
    return -1;
  }
  if (token.prefixWildcard) {
    if (candidate.ends_with(token.value)) {
      return 20 + static_cast<int>(candidate.size() - token.value.size());
    }
    return -1;
  }
  if (!token.numeric && candidate.starts_with(token.value)) {
    return 10 + static_cast<int>(candidate.size() - token.value.size());
  }
  return -1;
}

void scoreNumericCandidate(const QueryToken &token, uint32_t value,
                           int &bestScore) noexcept {
  if (value == 0) {
    return;
  }
  std::array<char, 16> buffer{};
  const auto [ptr, ec] =
      std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
  if (ec != std::errc{}) {
    return;
  }
  const std::string_view numStr(buffer.data(),
                                static_cast<size_t>(ptr - buffer.data()));
  const int s = scoreTokenMatch(token, numStr);
  if (s >= 0 && s < bestScore) {
    bestScore = s;
  }
}

[[nodiscard]] int computeRelevanceScore(const BrushDisplayMeta &meta,
                                        std::string_view lowerQuery,
                                        const std::vector<QueryToken> &tokens) {
  if (lowerQuery.empty()) {
    return 0;
  }
  if (tokens.empty()) {
    return -1;
  }

  if (compareAsciiCaseInsensitive(meta.displayName, lowerQuery) == 0) {
    return 0;
  }

  int totalScore = 0;
  int termCount = 0;

  for (const auto &token : tokens) {
    int bestScore = std::numeric_limits<int>::max();

    const std::string_view blob = meta.searchBlobLower;
    size_t i = 0;
    int countedTerms = 0;
    while (i < blob.size()) {
      while (i < blob.size() &&
             std::isalnum(static_cast<unsigned char>(blob[i])) == 0) {
        ++i;
      }
      if (i >= blob.size()) {
        break;
      }
      const size_t start = i;
      while (i < blob.size() &&
             std::isalnum(static_cast<unsigned char>(blob[i])) != 0) {
        ++i;
      }
      ++countedTerms;
      const std::string_view term = blob.substr(start, i - start);
      const int s = scoreTokenMatch(token, term);
      if (s >= 0 && s < bestScore) {
        bestScore = s;
      }
    }
    termCount = countedTerms;

    if (token.numeric) {
      scoreNumericCandidate(token, meta.serverId, bestScore);
      scoreNumericCandidate(token, meta.clientId, bestScore);
      scoreNumericCandidate(token, meta.sortId, bestScore);
    }

    if (bestScore == std::numeric_limits<int>::max()) {
      return -1;
    }
    totalScore += bestScore;
  }

  return totalScore + termCount;
}

[[nodiscard]] std::string_view
entrySortName(const BrushDisplayMeta &meta) noexcept {
  if (meta.isRaw && !meta.labelLine2.empty()) {
    return meta.labelLine2;
  }
  return meta.displayName;
}

} // namespace

std::string toAsciiLower(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (const char ch : text) {
    out.push_back(
        static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
  }
  return out;
}

std::string_view trimAsciiWhitespace(std::string_view text) noexcept {
  size_t begin = 0;
  while (begin < text.size() &&
         std::isspace(static_cast<unsigned char>(text[begin])) != 0) {
    ++begin;
  }
  size_t end = text.size();
  while (end > begin &&
         std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
    --end;
  }
  return text.substr(begin, end - begin);
}

BrushDisplayMeta
resolveBrushDisplayMeta(const Brushes::IBrush *brush,
                        const Brushes::BrushRegistry *registry,
                        const Services::ClientDataService *clientData) {
  BrushDisplayMeta meta;
  if (!brush) {
    return meta;
  }

  const Brushes::BrushType type = brush->getType();
  meta.type = type;
  meta.typeLabel = brushCategoryLabel(type);
  meta.dogEarCategory = classifyBrushDogEarCategory(type);
  meta.isRaw = (type == Brushes::BrushType::Raw);

  if (type == Brushes::BrushType::Raw) {
    const auto *rawBrush = dynamic_cast<const Brushes::RawBrush *>(brush);
    const uint16_t itemId =
        rawBrush ? rawBrush->getItemId()
                 : static_cast<uint16_t>(brush->getLookId());
    meta.serverId = itemId;
    meta.sortId = itemId;

    const Domain::ItemType *itemType =
        (rawBrush && rawBrush->getCachedType())
            ? rawBrush->getCachedType()
            : (clientData && itemId != 0
                   ? clientData->getItemTypeByServerId(itemId)
                   : nullptr);
    if (itemType) {
      meta.clientId = static_cast<uint16_t>(itemType->client_id);
      if (!itemType->name.empty()) {
        std::string_view suffix = itemType->editor_suffix;
        if (suffix.empty()) {
          if (itemType->hookSouth()) {
            suffix = " (Hook South)";
          } else if (itemType->hookEast()) {
            suffix = " (Hook East)";
          }
        }
        meta.displayName =
            std::format("{} - {}{}", itemId, itemType->name, suffix);
      } else {
        meta.displayName = std::to_string(itemId);
      }
    } else {
      meta.displayName = std::to_string(itemId);
    }
  } else if (type == Brushes::BrushType::Creature) {
    const auto preview = brush->getPreviewDescriptor();
    meta.sortId = preview.outfit.lookType != 0
                      ? static_cast<uint32_t>(preview.outfit.lookType)
                      : static_cast<uint32_t>(preview.outfit.lookItem);
    meta.displayName = brush->getName();
  } else if (type == Brushes::BrushType::Border) {
    const auto *borderBrush =
        dynamic_cast<const Brushes::BorderBrush *>(brush);
    const uint16_t previewId = brush->getPreviewItemId();
    meta.sortId = borderBrush ? borderBrush->getBorderId()
                              : static_cast<uint32_t>(previewId);
    if (previewId != 0) {
      meta.serverId = previewId;
      if (clientData) {
        if (const auto *itemType =
                clientData->getItemTypeByServerId(previewId)) {
          meta.clientId = static_cast<uint16_t>(itemType->client_id);
        }
      }
    }
    meta.displayName = brush->getName();
  } else if (type == Brushes::BrushType::Ground ||
             type == Brushes::BrushType::Wall ||
             type == Brushes::BrushType::WallDecoration ||
             type == Brushes::BrushType::Doodad ||
             type == Brushes::BrushType::Table ||
             type == Brushes::BrushType::Carpet ||
             type == Brushes::BrushType::Door) {
    const auto preview = brush->getPreviewDescriptor();
    if (preview.kind == Brushes::BrushPreviewKind::ClientItem &&
        preview.numericId != 0) {
      if (preview.numericId <= 0xFFFFu) {
        meta.clientId = static_cast<uint16_t>(preview.numericId);
      }
      if (const auto sid = Utils::ResolveBrushDisplayServerId(brush, clientData);
          sid.has_value() && *sid <= 0xFFFFu) {
        meta.serverId = static_cast<uint16_t>(*sid);
        meta.sortId = *sid;
      } else {
        meta.sortId = preview.numericId;
      }
    } else {
      const uint32_t lookId =
          (preview.kind == Brushes::BrushPreviewKind::ServerItem &&
           preview.numericId != 0)
              ? preview.numericId
              : brush->getLookId();
      const uint32_t itemId =
          lookId != 0 ? lookId : static_cast<uint32_t>(brush->getPreviewItemId());
      meta.sortId = itemId;
      if (itemId > 0 && itemId <= 0xFFFFu) {
        meta.serverId = static_cast<uint16_t>(itemId);
        if (clientData) {
          if (const auto *itemType = clientData->getItemTypeByServerId(itemId)) {
            meta.clientId = static_cast<uint16_t>(itemType->client_id);
          }
        }
      }
    }
    meta.displayName = brush->getName();
  } else {
    meta.sortId =
        registry ? static_cast<uint32_t>(registry->getBrushId(brush)) : 0u;
    meta.displayName = brush->getName();
  }

  if (meta.displayName.empty()) {
    meta.displayName = meta.typeLabel;
  }

  splitDisplayLabels(meta.displayName, meta.labelLine1, meta.labelLine2);

  meta.searchBlobLower = toAsciiLower(meta.displayName);
  meta.searchBlobLower.push_back(' ');
  meta.searchBlobLower += toAsciiLower(meta.typeLabel);

  return meta;
}

bool matchesPaletteFilter(const BrushDisplayMeta &meta,
                          std::string_view query) {
  const std::string_view trimmed = trimAsciiWhitespace(query);
  if (trimmed.empty()) {
    return true;
  }
  const std::string lowerQuery = toAsciiLower(trimmed);
  const auto tokens = parseQueryTokens(lowerQuery);
  return computeRelevanceScore(meta, lowerQuery, tokens) >= 0;
}

void PaletteGridModel::applyFilterAndSort(
    std::vector<PaletteDisplayEntry> &entries, std::string_view trimmedQuery,
    Services::PaletteSortKey sortKey,
    Services::PaletteSortDirection sortDir) const {
  if (!trimmedQuery.empty()) {
    const std::string lowerQuery = toAsciiLower(trimmedQuery);
    const auto tokens = parseQueryTokens(lowerQuery);

    struct ScoredEntry {
      PaletteDisplayEntry entry;
      int score = 0;
    };

    std::vector<ScoredEntry> matched;
    matched.reserve(entries.size());
    for (auto &entry : entries) {
      const int score = computeRelevanceScore(entry.meta, lowerQuery, tokens);
      if (score >= 0) {
        matched.push_back({std::move(entry), score});
      }
    }

    if (sortKey == Services::PaletteSortKey::Default) {
      std::stable_sort(matched.begin(), matched.end(),
                       [](const ScoredEntry &a, const ScoredEntry &b) {
                         return a.score < b.score;
                       });
    }

    entries.clear();
    entries.reserve(matched.size());
    for (auto &item : matched) {
      entries.push_back(std::move(item.entry));
    }
  }

  if (sortKey != Services::PaletteSortKey::Default) {
    const bool ascending =
        (sortDir == Services::PaletteSortDirection::Ascending);
    std::stable_sort(
        entries.begin(), entries.end(),
        [sortKey, ascending](const PaletteDisplayEntry &a,
                             const PaletteDisplayEntry &b) {
          if (sortKey == Services::PaletteSortKey::ById) {
            if (a.meta.sortId != b.meta.sortId) {
              return ascending ? (a.meta.sortId < b.meta.sortId)
                               : (a.meta.sortId > b.meta.sortId);
            }
            const int cmp = compareAsciiCaseInsensitive(entrySortName(a.meta),
                                                        entrySortName(b.meta));
            return cmp != 0 ? (ascending ? (cmp < 0) : (cmp > 0)) : false;
          }

          const int cmp = compareAsciiCaseInsensitive(entrySortName(a.meta),
                                                      entrySortName(b.meta));
          if (cmp != 0) {
            return ascending ? (cmp < 0) : (cmp > 0);
          }
          if (a.meta.sortId != b.meta.sortId) {
            return ascending ? (a.meta.sortId < b.meta.sortId)
                             : (a.meta.sortId > b.meta.sortId);
          }
          return false;
        });
  }
}

} // namespace MapEditor::UI
