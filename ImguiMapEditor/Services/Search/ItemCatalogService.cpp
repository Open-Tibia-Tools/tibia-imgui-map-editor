#include "Services/Search/ItemCatalogService.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <limits>
#include <string_view>
#include <tuple>
#include <utility>

#include "Domain/CreatureType.h"
#include "Services/ClientDataService.h"
#include "Utils/AsciiStringUtils.h"

namespace MapEditor::Services::Search {

namespace {

using Domain::ItemFlag;
using Domain::Search::FindItemPropertyFilter;
using Domain::Search::FindItemSortDir;
using Domain::Search::FindItemSortKey;
using Domain::Search::FindItemTypeFilter;

constexpr uint32_t kMinCatalogServerId = 100u;

struct QueryToken {
  std::string value;
  std::optional<uint32_t> numeric_value;
  bool numeric = false;
  bool prefix_wildcard = false;
  bool suffix_wildcard = false;
};

struct ParsedQuery {
  std::string lower_text;
  std::vector<QueryToken> tokens;
};

[[nodiscard]] constexpr bool isAsciiDigit(char ch) noexcept {
  return ch >= '0' && ch <= '9';
}

[[nodiscard]] constexpr bool isAsciiAlnum(char ch) noexcept {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
         isAsciiDigit(ch);
}

[[nodiscard]] std::string_view
trimTokenPunctuation(std::string_view value) noexcept {
  while (!value.empty() && !isAsciiAlnum(value.front()) &&
         value.front() != '*') {
    value.remove_prefix(1);
  }
  while (!value.empty() && !isAsciiAlnum(value.back()) &&
         value.back() != '*') {
    value.remove_suffix(1);
  }
  return value;
}

[[nodiscard]] std::optional<uint32_t>
parseUnsigned32(std::string_view text) noexcept {
  if (text.empty()) {
    return std::nullopt;
  }
  uint32_t value = 0;
  const char *begin = text.data();
  const char *end = begin + text.size();
  const auto [ptr, ec] = std::from_chars(begin, end, value);
  return (ec == std::errc{} && ptr == end) ? std::optional<uint32_t>{value}
                                           : std::nullopt;
}

[[nodiscard]] std::vector<QueryToken>
parseQueryTokens(std::string_view lower_text) {
  std::vector<QueryToken> tokens;
  size_t cursor = 0;

  while (cursor < lower_text.size()) {
    while (cursor < lower_text.size() &&
           Utils::isAsciiSpace(lower_text[cursor])) {
      ++cursor;
    }
    if (cursor >= lower_text.size()) {
      break;
    }

    size_t next = cursor;
    while (next < lower_text.size() && !Utils::isAsciiSpace(lower_text[next])) {
      ++next;
    }

    std::string_view raw =
        trimTokenPunctuation(lower_text.substr(cursor, next - cursor));
    cursor = next;
    if (raw.empty()) {
      continue;
    }

    QueryToken token;
    token.prefix_wildcard = raw.starts_with('*');
    token.suffix_wildcard = raw.ends_with('*');
    if (token.prefix_wildcard) {
      raw.remove_prefix(1);
    }
    if (token.suffix_wildcard && !raw.empty()) {
      raw.remove_suffix(1);
    }

    token.value.reserve(raw.size());
    bool all_digits = true;
    for (const char ch : raw) {
      if (isAsciiAlnum(ch)) {
        token.value.push_back(ch);
        all_digits = all_digits && isAsciiDigit(ch);
      }
    }
    if (token.value.empty()) {
      continue;
    }

    token.numeric = all_digits;
    if (token.numeric) {
      token.numeric_value = parseUnsigned32(token.value);
    }
    tokens.push_back(std::move(token));
  }
  return tokens;
}

[[nodiscard]] ParsedQuery parseFinderQuery(std::string_view query_text) {
  ParsedQuery parsed;
  parsed.lower_text =
      Utils::toLowerAscii(Utils::trimAsciiWhitespace(query_text));
  parsed.tokens = parseQueryTokens(parsed.lower_text);
  return parsed;
}

[[nodiscard]] int scoreTokenAgainstTerm(const QueryToken &token,
                                        std::string_view term) noexcept {
  if (token.value == term) {
    return 0;
  }
  if (token.prefix_wildcard && token.suffix_wildcard) {
    return (term.find(token.value) != std::string_view::npos)
               ? 30 + static_cast<int>(term.size() - token.value.size())
               : -1;
  }
  if (token.suffix_wildcard || (!token.numeric && !token.prefix_wildcard)) {
    return term.starts_with(token.value)
               ? 10 + static_cast<int>(term.size() - token.value.size())
               : -1;
  }
  if (token.prefix_wildcard) {
    return term.ends_with(token.value)
               ? 20 + static_cast<int>(term.size() - token.value.size())
               : -1;
  }
  return -1;
}

[[nodiscard]] int scoreNumericTokenAgainstId(const QueryToken &token,
                                             uint32_t id) noexcept {
  if (id == 0) {
    return -1;
  }
  if (!token.prefix_wildcard && !token.suffix_wildcard) {
    return (token.numeric_value.has_value() && *token.numeric_value == id) ? 0
                                                                           : -1;
  }
  std::array<char, 16> buf{};
  const auto [ptr, ec] = std::to_chars(buf.data(), buf.data() + buf.size(), id);
  if (ec != std::errc{}) {
    return -1;
  }
  const std::string_view id_sv(buf.data(), static_cast<size_t>(ptr - buf.data()));
  return scoreTokenAgainstTerm(token, id_sv);
}

[[nodiscard]] size_t countSearchTerms(const CatalogEntry &entry) noexcept {
  size_t count = entry.token_count;
  if (entry.is_creature) {
    return count + 2u; // Includes synthetic "creature" and "npc"/"monster" terms
  }
  if (entry.server_id != 0) {
    ++count;
  }
  if (entry.client_id != 0 && entry.client_id != entry.server_id) {
    ++count;
  }
  return count;
}

[[nodiscard]] int
scoreSingleToken(const CatalogEntry &entry, const QueryToken &token,
                 std::string_view token_arena,
                 std::span<const ItemCatalogService::TokenSpan> spans) noexcept {
  int best = std::numeric_limits<int>::max();
  const auto accept = [&best](int candidate) noexcept {
    if (candidate >= 0 && candidate < best) {
      best = candidate;
    }
  };

  if (token.numeric && !entry.is_creature) {
    accept(scoreNumericTokenAgainstId(token, entry.server_id));
    if (best == 0) {
      return 0;
    }
    if (entry.client_id != entry.server_id) {
      accept(scoreNumericTokenAgainstId(token, entry.client_id));
      if (best == 0) {
        return 0;
      }
    }
  }

  const size_t begin = entry.token_begin;
  const size_t end = begin + entry.token_count;
  for (size_t i = begin; i < end; ++i) {
    const auto span = spans[i];
    const std::string_view name_token(token_arena.data() + span.offset,
                                      span.length);
    accept(scoreTokenAgainstTerm(token, name_token));
    if (best == 0) {
      return 0;
    }
  }
  if (!token.numeric && entry.is_creature) {
    accept(scoreTokenAgainstTerm(token, "creature"));
    accept(scoreTokenAgainstTerm(token, entry.is_npc ? "npc" : "monster"));
  }
  return best == std::numeric_limits<int>::max() ? -1 : best;
}

[[nodiscard]] int
scoreEntryText(const CatalogEntry &entry, const ParsedQuery &parsed,
               std::string_view token_arena,
               std::span<const ItemCatalogService::TokenSpan> spans) noexcept {
  if (parsed.tokens.empty()) {
    return parsed.lower_text.empty() ? 0 : -1;
  }
  if (entry.lower_name == parsed.lower_text) {
    return 0;
  }
  int total_score = 0;
  for (const auto &token : parsed.tokens) {
    const int token_score =
        scoreSingleToken(entry, token, token_arena, spans);
    if (token_score < 0) {
      return -1;
    }
    total_score += token_score;
  }
  return total_score + static_cast<int>(countSearchTerms(entry));
}

[[nodiscard]] bool matchesMasks(const CatalogEntry &entry, uint32_t type_mask,
                                uint32_t prop_mask) noexcept {
  return (type_mask == 0u || (entry.type_mask & type_mask) != 0u) &&
         ((entry.prop_mask & prop_mask) == prop_mask);
}

[[nodiscard]] uint32_t effectiveSortId(const CatalogEntry &entry) noexcept {
  return entry.server_id > 0 ? entry.server_id : entry.client_id;
}

} // namespace

uint32_t
ItemCatalogService::computeTypeMask(const Domain::ItemType &item) noexcept {
  uint32_t mask = 0;
  const auto add = [&](FindItemTypeFilter::Flag f, bool cond) noexcept {
    if (cond) {
      mask |= static_cast<uint32_t>(f);
    }
  };
  add(FindItemTypeFilter::Flag::Depot, item.isDepot());
  add(FindItemTypeFilter::Flag::Mailbox, item.isMailbox());
  add(FindItemTypeFilter::Flag::TrashHolder, item.isTrashHolder());
  add(FindItemTypeFilter::Flag::Container, item.isContainer());
  add(FindItemTypeFilter::Flag::Door, item.isDoor());
  add(FindItemTypeFilter::Flag::MagicField, item.isMagicField());
  add(FindItemTypeFilter::Flag::Teleport, item.isTeleport());
  add(FindItemTypeFilter::Flag::Bed, item.isBed());
  add(FindItemTypeFilter::Flag::Key, item.isKey());
  add(FindItemTypeFilter::Flag::Podium, item.isPodium());
  add(FindItemTypeFilter::Flag::Weapon, item.isWeapon());
  add(FindItemTypeFilter::Flag::Ammo, item.isAmmo());
  add(FindItemTypeFilter::Flag::Armor, item.isArmor());
  add(FindItemTypeFilter::Flag::Rune, item.isRune());
  return mask;
}

uint32_t
ItemCatalogService::computePropertyMask(const Domain::ItemType &item) noexcept {
  uint32_t mask = 0;
  const auto add = [&](FindItemPropertyFilter::Flag f, bool cond) noexcept {
    if (cond) {
      mask |= static_cast<uint32_t>(f);
    }
  };
  // Property subgroup (7)
  add(FindItemPropertyFilter::Flag::Unpassable, item.isBlocking());
  add(FindItemPropertyFilter::Flag::Unmovable, !item.isMoveable());
  add(FindItemPropertyFilter::Flag::BlockMissiles, item.blocksProjectile());
  add(FindItemPropertyFilter::Flag::BlockPathfinder,
      item.hasFlag(ItemFlag::BlockPathfinder));
  add(FindItemPropertyFilter::Flag::HasElevation,
      item.hasFlag(ItemFlag::HasElevation) || item.elevation > 0);
  add(FindItemPropertyFilter::Flag::FloorChange,
      item.floor_change || item.hasFlag(ItemFlag::FloorChange));
  add(FindItemPropertyFilter::Flag::FullTile, item.hasFlag(ItemFlag::FullTile));
  // Interaction subgroup (7)
  add(FindItemPropertyFilter::Flag::Readable, item.isReadable());
  add(FindItemPropertyFilter::Flag::Writeable, item.isWriteable());
  add(FindItemPropertyFilter::Flag::Pickupable, item.isPickupable());
  add(FindItemPropertyFilter::Flag::ForceUse,
      item.hasFlag(ItemFlag::ForceUse) || item.hasFlag(ItemFlag::Useable));
  add(FindItemPropertyFilter::Flag::DistRead, item.allowDistRead());
  add(FindItemPropertyFilter::Flag::Rotatable,
      item.hasFlag(ItemFlag::Rotatable));
  add(FindItemPropertyFilter::Flag::Hangable, item.isHangable());
  // Visual subgroup (8)
  add(FindItemPropertyFilter::Flag::HasLight,
      item.light_level > 0 || item.light_color > 0);
  add(FindItemPropertyFilter::Flag::Animation,
      item.hasFlag(ItemFlag::Animation) || item.animate_always ||
          item.has_animation_data || item.frames > 1);
  add(FindItemPropertyFilter::Flag::AlwaysTop, item.always_on_top_order > 0);
  add(FindItemPropertyFilter::Flag::IgnoreLook,
      item.hasFlag(ItemFlag::IgnoreLook));
  add(FindItemPropertyFilter::Flag::HasCharges,
      item.charges > 0 || item.hasFlag(ItemFlag::ClientCharges) ||
          item.extra_chargeable);
  add(FindItemPropertyFilter::Flag::ClientCharges,
      item.hasFlag(ItemFlag::ClientCharges));
  add(FindItemPropertyFilter::Flag::Decays, item.decays());
  add(FindItemPropertyFilter::Flag::HasSpeed, item.speed > 0);
  return mask;
}

void ItemCatalogService::ensureCatalog(const ClientDataService &client_data,
                                       bool include_creatures) {
  (void)include_creatures;
  const uint64_t epoch = client_data.getCatalogEpoch();
  if (cache_valid_ && client_data_ptr_ == &client_data &&
      catalog_epoch_ == epoch) {
    return;
  }
  rebuildCatalog(client_data);
}

void ItemCatalogService::invalidate() noexcept {
  client_data_ptr_ = nullptr;
  catalog_epoch_ = 0;
  cache_valid_ = false;
  item_entry_count_ = 0;
  entries_.clear();
  token_arena_.clear();
  token_spans_.clear();
  match_scratch_.clear();
}

void ItemCatalogService::appendLowerTokens(std::string_view lower_value,
                                           uint32_t &out_begin,
                                           uint16_t &out_count) {
  out_begin = static_cast<uint32_t>(token_spans_.size());
  uint32_t count = 0;
  constexpr uint32_t kMaxTokensPerEntry = std::numeric_limits<uint16_t>::max();
  constexpr size_t kMaxSpanLen = std::numeric_limits<uint16_t>::max();

  size_t i = 0;
  const size_t n = lower_value.size();
  while (i < n && count < kMaxTokensPerEntry) {
    while (i < n && !isAsciiAlnum(lower_value[i])) {
      ++i;
    }
    if (i >= n) break;
    const size_t start = i;
    while (i < n && isAsciiAlnum(lower_value[i])) {
      ++i;
    }
    const size_t len = std::min(i - start, kMaxSpanLen);
    const auto offset = static_cast<uint32_t>(token_arena_.size());
    token_arena_.append(lower_value.data() + start, len);
    token_spans_.push_back(
        TokenSpan{.offset = offset, .length = static_cast<uint16_t>(len)});
    ++count;
  }
  out_count = static_cast<uint16_t>(count);
}

void ItemCatalogService::rebuildCatalog(const ClientDataService &client_data) {
  entries_.clear();
  token_arena_.clear();
  token_spans_.clear();

  const auto &items = client_data.getItemTypes();
  const auto &creatures = client_data.getCreatures();
  const size_t total_est = items.size() + creatures.size();
  entries_.reserve(total_est);
  token_arena_.reserve(total_est * 16u);
  token_spans_.reserve(total_est * 3u);

  for (const auto &item : items) {
    if (item.server_id < kMinCatalogServerId ||
        item.group == Domain::ItemGroup::Deprecated ||
        item.group == Domain::ItemGroup::Changes) {
      continue;
    }
    CatalogEntry entry;
    entry.server_id = item.server_id;
    entry.client_id = item.client_id;
    entry.name = !item.name.empty() ? item.name
                                    : std::format("Item #{}", item.server_id);
    entry.lower_name = Utils::toLowerAscii(entry.name);
    appendLowerTokens(entry.lower_name, entry.token_begin, entry.token_count);
    entry.has_decay = item.decays();
    entry.type_mask = computeTypeMask(item);
    entry.prop_mask = computePropertyMask(item);
    entries_.push_back(std::move(entry));
  }

  // Pre-sort item partition in Default empty-text order so empty Default
  // queries become O(N) with zero sorting.
  std::sort(entries_.begin(), entries_.end(),
            [](const CatalogEntry &a, const CatalogEntry &b) noexcept {
              return std::tie(a.client_id, a.server_id, a.lower_name) <
                     std::tie(b.client_id, b.server_id, b.lower_name);
            });
  item_entry_count_ = entries_.size();

  constexpr uint32_t kCreatureMask =
      static_cast<uint32_t>(FindItemTypeFilter::Flag::Creature);
  for (const auto &creature : creatures) {
    if (!creature || creature->name.empty()) {
      continue;
    }
    CatalogEntry entry;
    entry.is_creature = true;
    entry.name = creature->name;
    entry.lower_name = Utils::toLowerAscii(entry.name);
    appendLowerTokens(entry.lower_name, entry.token_begin, entry.token_count);
    entry.creature_outfit = creature->outfit;
    entry.is_npc = creature->is_npc;
    entry.type_mask = kCreatureMask;
    entries_.push_back(std::move(entry));
  }

  std::sort(entries_.begin() + static_cast<std::ptrdiff_t>(item_entry_count_),
            entries_.end(),
            [](const CatalogEntry &a, const CatalogEntry &b) noexcept {
              return std::tie(a.lower_name, a.is_npc) <
                     std::tie(b.lower_name, b.is_npc);
            });

  client_data_ptr_ = &client_data;
  catalog_epoch_ = client_data.getCatalogEpoch();
  cache_valid_ = true;
}

void ItemCatalogService::sortMatches(FindItemSortKey sort_key,
                                     FindItemSortDir sort_dir,
                                     bool empty_text) {
  const bool asc = sort_dir == FindItemSortDir::Ascending;
  std::ranges::sort(match_scratch_, [&](const ScoredMatch &lhs,
                                        const ScoredMatch &rhs) noexcept {
    const auto &a = entries_[lhs.index];
    const auto &b = entries_[rhs.index];
    switch (sort_key) {
    case FindItemSortKey::Default:
      if (empty_text) {
        return std::tie(a.is_creature, a.client_id, a.server_id, a.lower_name) <
               std::tie(b.is_creature, b.client_id, b.server_id, b.lower_name);
      }
      return std::tie(lhs.score, lhs.token_count, a.lower_name, a.server_id,
                      a.client_id) < std::tie(rhs.score, rhs.token_count,
                                              b.lower_name, b.server_id,
                                              b.client_id);

    case FindItemSortKey::ById: {
      if (a.is_creature != b.is_creature) {
        return !a.is_creature;
      }
      if (a.is_creature) {
        const int cmp = a.lower_name.compare(b.lower_name);
        return cmp != 0 ? (asc ? cmp < 0 : cmp > 0) : (a.is_npc < b.is_npc);
      }
      const uint32_t id_a = effectiveSortId(a);
      const uint32_t id_b = effectiveSortId(b);
      if (id_a != id_b) {
        return asc ? (id_a < id_b) : (id_a > id_b);
      }
      if (a.client_id != b.client_id) {
        return asc ? (a.client_id < b.client_id) : (a.client_id > b.client_id);
      }
      const int cmp = a.lower_name.compare(b.lower_name);
      return asc ? (cmp < 0) : (cmp > 0);
    }

    case FindItemSortKey::ByName: {
      const int cmp = a.lower_name.compare(b.lower_name);
      if (cmp != 0) {
        return asc ? (cmp < 0) : (cmp > 0);
      }
      if (a.is_creature != b.is_creature) {
        return !a.is_creature;
      }
      const uint32_t id_a = effectiveSortId(a);
      const uint32_t id_b = effectiveSortId(b);
      if (id_a != id_b) {
        return asc ? (id_a < id_b) : (id_a > id_b);
      }
      return asc ? (a.client_id < b.client_id) : (a.client_id > b.client_id);
    }
    }
    return false;
  });
}

void ItemCatalogService::query(const ClientDataService &client_data,
                               const Domain::Search::FindItemQuery &find_query,
                               std::vector<size_t> &out_indices) {
  ensureCatalog(client_data, find_query.include_creatures);

  const ParsedQuery parsed = parseFinderQuery(find_query.text);
  const uint32_t type_mask = find_query.type_filter.bits;
  const uint32_t prop_mask = find_query.prop_filter.bits;
  const bool empty_text = parsed.lower_text.empty();
  const size_t scan_end =
      find_query.include_creatures ? entries_.size() : item_entry_count_;

  // Fast path: entries_ is already pre-sorted in Default empty-text order.
  if (empty_text && find_query.sort_key == FindItemSortKey::Default) {
    out_indices.clear();
    out_indices.reserve(scan_end);
    for (size_t i = 0; i < scan_end; ++i) {
      if (matchesMasks(entries_[i], type_mask, prop_mask)) {
        out_indices.push_back(i);
      }
    }
    return;
  }

  match_scratch_.clear();
  match_scratch_.reserve(scan_end);

  const std::string_view arena_view(token_arena_);
  const std::span<const TokenSpan> spans_view(token_spans_);
  for (size_t i = 0; i < scan_end; ++i) {
    const auto &entry = entries_[i];
    if (!matchesMasks(entry, type_mask, prop_mask)) {
      continue;
    }
    const int score =
        empty_text ? 0 : scoreEntryText(entry, parsed, arena_view, spans_view);
    if (score >= 0) {
      match_scratch_.push_back(ScoredMatch{i, score, entry.token_count});
    }
  }

  sortMatches(find_query.sort_key, find_query.sort_dir, empty_text);

  out_indices.clear();
  out_indices.reserve(match_scratch_.size());
  for (const auto &match : match_scratch_) {
    out_indices.push_back(match.index);
  }
}

void ItemCatalogService::extractSearchTargets(
    std::span<const size_t> filtered_indices,
    std::vector<uint32_t> &out_item_ids,
    std::vector<std::string> &out_creature_names) const {
  out_item_ids.clear();
  out_creature_names.clear();
  out_item_ids.reserve(filtered_indices.size());

  for (const size_t idx : filtered_indices) {
    if (idx >= entries_.size()) {
      continue;
    }
    const auto &entry = entries_[idx];
    if (entry.is_creature) {
      if (!entry.name.empty()) {
        out_creature_names.push_back(entry.name);
      }
    } else if (entry.server_id > 0) {
      out_item_ids.push_back(entry.server_id);
    }
  }
}

Domain::Search::SearchQuery ItemCatalogService::buildFilteredSearchQuery(
    std::span<const size_t> filtered_indices,
    Domain::Search::SearchScope scope) const {
  Domain::Search::SearchQuery result;
  result.scope = scope;
  result.categories = Domain::Search::SearchCategory::None;
  extractSearchTargets(filtered_indices, result.target_item_ids,
                       result.target_creature_names);
  const size_t count =
      result.target_item_ids.size() + result.target_creature_names.size();
  result.title = std::format("Filtered Search ({} items)", count);
  return result;
}

std::optional<size_t> ItemCatalogService::findSelectionPosition(
    std::span<const size_t> filtered_indices,
    const Domain::Search::FindItemSelectionKey &selection_key) const noexcept {
  if (!Domain::Search::hasSelection(selection_key)) {
    return std::nullopt;
  }
  for (size_t pos = 0; pos < filtered_indices.size(); ++pos) {
    const size_t entry_idx = filtered_indices[pos];
    if (entry_idx < entries_.size() &&
        entries_[entry_idx].matchesSelection(selection_key)) {
      return pos;
    }
  }
  return std::nullopt;
}

} // namespace MapEditor::Services::Search
