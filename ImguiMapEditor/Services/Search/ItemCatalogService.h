#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/Search/FindItemFilter.h"
#include "Domain/Search/SearchTypes.h"

namespace MapEditor::Services {
class ClientDataService;
} // namespace MapEditor::Services

namespace MapEditor::Services::Search {

/**
 * Value-only catalog row representing either an item definition or a creature
 * type for FindItemDialog. Stores zero pointers to ItemType or CreatureType so
 * entries stay safe across client reloads and frames.
 */
struct CatalogEntry {
  bool is_creature = false;
  uint32_t server_id = 0;
  uint32_t client_id = 0;
  std::string name;
  std::string lower_name;
  uint32_t token_begin = 0; // Start index into ItemCatalogService token span table
  uint16_t token_count = 0; // Number of lowercase alphanumeric tokens
  Domain::Outfit creature_outfit{};
  bool is_npc = false;
  bool has_decay = false;
  uint32_t type_mask = 0; // 15 OR bits (Domain::Search::FindItemTypeFilter)
  uint32_t prop_mask = 0; // 22 AND bits (Domain::Search::FindItemPropertyFilter)

  [[nodiscard]] Domain::Search::FindItemSelectionKey selectionKey() const {
    if (is_creature) {
      if (lower_name.empty()) {
        return std::monostate{};
      }
      return lower_name;
    }
    if (server_id == 0) {
      return std::monostate{};
    }
    return server_id;
  }

  [[nodiscard]] bool matchesSelection(
      const Domain::Search::FindItemSelectionKey &key) const noexcept {
    if (is_creature) {
      const auto *creature_key = std::get_if<std::string>(&key);
      return creature_key != nullptr && !lower_name.empty() &&
             *creature_key == lower_name;
    }
    const auto *item_key = std::get_if<uint32_t>(&key);
    return item_key != nullptr && server_id != 0 && *item_key == server_id;
  }
};

/**
 * Cached value-only item & creature catalog with RME Redux-parity 15-OR +
 * 22-AND filtering, wildcard/numeric relevance scoring, and sorting.
 *
 * Uses a single unified cache (items + creatures) backed by a flat contiguous
 * token arena so toggling include_creatures never triggers catalog rebuilds.
 */
class ItemCatalogService {
public:
  struct TokenSpan {
    uint32_t offset = 0;
    uint16_t length = 0;
  };

  ItemCatalogService() = default;
  ~ItemCatalogService() = default;

  /**
   * Ensures the unified value catalog (items + creatures) is synchronized with
   * client_data, keyed on (const ClientDataService*, catalog_epoch).
   * include_creatures is accepted for API compatibility; both items and
   * creatures stay cached to avoid rebuild thrashing on mode toggles.
   */
  void ensureCatalog(const ClientDataService &client_data,
                     bool include_creatures = true);

  /**
   * Drops the cached catalog and forces a full rebuild on the next query.
   */
  void invalidate() noexcept;

  /**
   * Filters and sorts the catalog for find_query, writing matching entry
   * indices (into entries()) into out_indices.
   */
  void query(const ClientDataService &client_data,
             const Domain::Search::FindItemQuery &find_query,
             std::vector<size_t> &out_indices);

  /**
   * Extracts all server item IDs and creature names referenced by
   * filtered_indices with no arbitrary cap (for "Search Filtered").
   */
  void extractSearchTargets(
      std::span<const size_t> filtered_indices,
      std::vector<uint32_t> &out_item_ids,
      std::vector<std::string> &out_creature_names) const;

  /**
   * Builds a complete SearchQuery for "Search Filtered" from filtered_indices.
   */
  [[nodiscard]] Domain::Search::SearchQuery buildFilteredSearchQuery(
      std::span<const size_t> filtered_indices,
      Domain::Search::SearchScope scope =
          Domain::Search::SearchScope::Map) const;

  /**
   * Finds the 0-based position inside filtered_indices whose CatalogEntry
   * matches selection_key, if present.
   */
  [[nodiscard]] std::optional<size_t> findSelectionPosition(
      std::span<const size_t> filtered_indices,
      const Domain::Search::FindItemSelectionKey &selection_key) const noexcept;

  [[nodiscard]] const std::vector<CatalogEntry> &entries() const noexcept {
    return entries_;
  }

  [[nodiscard]] std::string_view
  tokenView(size_t span_index) const noexcept {
    if (span_index >= token_spans_.size()) return {};
    const TokenSpan span = token_spans_[span_index];
    return std::string_view(token_arena_.data() + span.offset, span.length);
  }

  [[nodiscard]] bool isCacheValid() const noexcept { return cache_valid_; }
  [[nodiscard]] uint64_t cachedEpoch() const noexcept { return catalog_epoch_; }

  [[nodiscard]] static uint32_t
  computeTypeMask(const Domain::ItemType &item) noexcept;

  [[nodiscard]] static uint32_t
  computePropertyMask(const Domain::ItemType &item) noexcept;

private:
  struct ScoredMatch {
    size_t index = 0;
    int score = 0;
    size_t token_count = 0;
  };

  void appendLowerTokens(std::string_view lower_value, uint32_t &out_begin,
                         uint16_t &out_count);
  void rebuildCatalog(const ClientDataService &client_data);
  void sortMatches(Domain::Search::FindItemSortKey sort_key,
                   Domain::Search::FindItemSortDir sort_dir, bool empty_text);

  const ClientDataService *client_data_ptr_ = nullptr;
  uint64_t catalog_epoch_ = 0;
  bool cache_valid_ = false;
  size_t item_entry_count_ = 0;

  std::vector<CatalogEntry> entries_;
  std::string token_arena_;
  std::vector<TokenSpan> token_spans_;
  std::vector<ScoredMatch> match_scratch_;
};

} // namespace MapEditor::Services::Search
