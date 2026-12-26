#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Utils/BrushPreviewResolver.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"
#include "Utils/AsciiStringUtils.h"

#include <algorithm>
#include <array>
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

[[nodiscard]] constexpr bool isAsciiAlphaNum(char ch) noexcept {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
         (ch >= '0' && ch <= '9');
}

[[nodiscard]] constexpr bool isAsciiDigit(char ch) noexcept {
  return ch >= '0' && ch <= '9';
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
    line1 = std::string(
        MapEditor::Utils::trimAsciiWhitespace(displayName.substr(0, dashPos)));
    line2 = std::string(
        MapEditor::Utils::trimAsciiWhitespace(displayName.substr(dashPos + 3)));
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
      line1 = std::string(MapEditor::Utils::trimAsciiWhitespace(
          displayName.substr(0, bestSpace)));
      line2 = std::string(MapEditor::Utils::trimAsciiWhitespace(
          displayName.substr(bestSpace + 1)));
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
           MapEditor::Utils::isAsciiSpace(lower[cursor])) {
      ++cursor;
    }
    if (cursor >= lower.size()) {
      break;
    }

    size_t next = cursor;
    while (next < lower.size() &&
           !MapEditor::Utils::isAsciiSpace(lower[next])) {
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
      if (isAsciiAlphaNum(ch)) {
        token.value.push_back(ch);
      }
    }

    if (token.value.empty()) {
      continue;
    }

    token.numeric = std::all_of(
        token.value.begin(), token.value.end(),
        [](char ch) { return isAsciiDigit(ch); });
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

  if (MapEditor::Utils::equalsIgnoreCaseAscii(meta.displayName, lowerQuery)) {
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
      while (i < blob.size() && !isAsciiAlphaNum(blob[i])) {
        ++i;
      }
      if (i >= blob.size()) {
        break;
      }
      const size_t start = i;
      while (i < blob.size() && isAsciiAlphaNum(blob[i])) {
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
  if (meta.isRaw) {
    return meta.labelLine2;
  }
  return meta.displayName;
}

} // namespace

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
    const auto *rawBrush = Brushes::asBrush<Brushes::RawBrush>(brush);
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
    }
    meta.displayName = formatRawDisplayName(itemId, itemType);
  } else if (type == Brushes::BrushType::Creature) {
    const auto *creatureBrush =
        Brushes::asBrush<Brushes::CreatureBrush>(brush);
    if (creatureBrush) {
      meta.typeLabel = creatureBrush->isNpc() ? "NPC" : "Monster";
    }
    const auto preview = brush->getPreviewDescriptor();
    meta.sortId = preview.outfit.lookType != 0
                      ? static_cast<uint32_t>(preview.outfit.lookType)
                      : static_cast<uint32_t>(preview.outfit.lookItem);
    meta.displayName = brush->getName();
  } else if (type == Brushes::BrushType::Border) {
    const auto *borderBrush = Brushes::asBrush<Brushes::BorderBrush>(brush);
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

  meta.searchBlobLower = MapEditor::Utils::toLowerAscii(meta.displayName);
  meta.searchBlobLower.push_back(' ');
  meta.searchBlobLower += MapEditor::Utils::toLowerAscii(meta.typeLabel);
  if (type == Brushes::BrushType::Creature) {
    meta.searchBlobLower += " creature";
  }

  return meta;
}

bool matchesPaletteFilter(const BrushDisplayMeta &meta,
                          std::string_view query) {
  const std::string_view trimmed = MapEditor::Utils::trimAsciiWhitespace(query);
  if (trimmed.empty()) {
    return true;
  }
  const std::string lowerQuery = MapEditor::Utils::toLowerAscii(trimmed);
  const auto tokens = parseQueryTokens(lowerQuery);
  return computeRelevanceScore(meta, lowerQuery, tokens) >= 0;
}

void PaletteGridModel::applyFilterAndSort(
    std::vector<PaletteDisplayEntry> &entries, std::string_view trimmedQuery,
    Services::PaletteSortKey sortKey,
    Services::PaletteSortDirection sortDir) const {
  if (!trimmedQuery.empty()) {
    const std::string lowerQuery = MapEditor::Utils::toLowerAscii(trimmedQuery);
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
            const int cmp = MapEditor::Utils::compareIgnoreCaseAscii(
                entrySortName(a.meta), entrySortName(b.meta));
            return cmp != 0 ? (ascending ? (cmp < 0) : (cmp > 0)) : false;
          }

          const std::string_view nameA = entrySortName(a.meta);
          const std::string_view nameB = entrySortName(b.meta);
          const bool emptyA = nameA.empty();
          const bool emptyB = nameB.empty();
          if (emptyA != emptyB) {
            return !emptyA;
          }
          const int cmp = MapEditor::Utils::compareIgnoreCaseAscii(nameA, nameB);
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
