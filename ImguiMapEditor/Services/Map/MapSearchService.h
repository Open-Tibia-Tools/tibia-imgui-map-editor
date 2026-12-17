#pragma once
#include "Domain/Search/MapSearchResult.h"
#include "Domain/Search/SearchFilterTypes.h"
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace MapEditor {

namespace Domain { 
    class Chunk;
    class ChunkedMap; 
    class Tile;
    class Item;
    class ItemDefinition;
    using ItemType = ItemDefinition;
}

namespace Services {

class ClientDataService;

/**
 * Mode for map search operations.
 */
enum class MapSearchMode {
    ByName,       // Fuzzy name match
    ByServerId,   // Exact server ID
    ByClientId    // Exact client ID
};

/**
 * Service for searching items/creatures ON THE MAP.
 * Iterates map tiles on the main thread (either synchronously or via
 * chunk-by-chunk incremental scanning in SearchController) to stay free of
 * data races against live ChunkedMap edits.
 */
class MapSearchService {
public:
    MapSearchService() = default;
    ~MapSearchService() = default;
    
    // Non-copyable
    MapSearchService(const MapSearchService&) = delete;
    MapSearchService& operator=(const MapSearchService&) = delete;
    
    /**
     * Set the map to search
     */
    void setMap(const Domain::ChunkedMap* map) { map_ = map; }
    const Domain::ChunkedMap* getMapAddr() const { return map_; }
    
    /**
     * Set client data for item name lookup
     */
    void setClientData(const Services::ClientDataService* data) { client_data_ = data; }
    
    /**
     * Search the map for items/creatures matching query.
     * @param query Search string (name or ID)
     * @param mode Search mode (name, server ID, client ID)
     * @param search_items Include items in search
     * @param search_creatures Include creatures in search
     * @param limit Maximum results
     * @return Vector of map search results
     */
    std::vector<Domain::Search::MapSearchResult> search(
        const std::string& query,
        MapSearchMode mode = MapSearchMode::ByName,
        bool search_items = true,
        bool search_creatures = true,
        size_t limit = 1000
    ) const;
    
    /**
     * Search the ITEM DATABASE (not map) for items matching filters.
     * Used for Advanced Search preview - shows matching item types.
     * @param query Fuzzy text or numeric ID
     * @param types Type filter (OR logic)
     * @param properties Property filter (AND logic)
     * @param limit Maximum results
     * @return Vector of matching ItemType pointers
     */
    /**
     * Single-pass multi-mode search. Checks server ID, client ID, and name
     * (fuzzy) in one map scan. When query is numeric, all three modes apply;
     * when text, only name mode. Returns combined deduplicated results.
     */
    std::vector<Domain::Search::MapSearchResult> searchMulti(
        const std::string& query,
        bool search_items,
        bool search_creatures,
        size_t limit = 100000
    ) const;

    std::vector<const Domain::ItemType*> searchItemDatabase(
        const std::string& query,
        const Domain::Search::TypeFilter& types,
        const Domain::Search::PropertyFilter& properties,
        size_t limit = 100
    ) const;

    /**
     * Find all items on the map with a unique ID assigned.
     */
    std::vector<Domain::Search::MapSearchResult> searchByUnique(size_t limit = 100000) const;

    /**
     * Find all items on the map with an action ID assigned.
     */
    std::vector<Domain::Search::MapSearchResult> searchByAction(size_t limit = 100000) const;

    /**
     * Find all container items on the map (type=container OR has container items).
     */
    std::vector<Domain::Search::MapSearchResult> searchByContainer(size_t limit = 100000) const;

    enum class SearchCondition { Unique, Action, Container, Writeable };

    struct MultiQuery {
        std::string query_lower;
        uint16_t search_id = 0;
        bool is_numeric = false;
        bool search_items = true;
        bool search_creatures = true;
    };

    [[nodiscard]] MultiQuery prepareMultiQuery(
        const std::string& query, bool search_items, bool search_creatures) const;

    void searchChunkMulti(
        const Domain::Chunk& chunk, const MultiQuery& q,
        std::unordered_set<uint64_t>& seen,
        std::vector<Domain::Search::MapSearchResult>& results,
        size_t limit) const;

    void searchChunkByCondition(
        const Domain::Chunk& chunk, SearchCondition cond,
        std::vector<Domain::Search::MapSearchResult>& results,
        size_t limit) const;

    /**
     * Find all writeable items on the map (non-empty text).
     */
    std::vector<Domain::Search::MapSearchResult> searchByWriteable(size_t limit = 100000) const;
    
private:
    struct SearchMatch {
        bool matches = false;
        std::string displayName;
        std::string infoLine;
    };

    SearchMatch evaluateSearchCondition(const Domain::Item* item, SearchCondition cond) const;

    std::vector<Domain::Search::MapSearchResult> searchByCondition(SearchCondition cond, size_t limit) const;
    void processContainerItems(const Domain::Item* container, const Domain::Tile* tile,
                               SearchCondition cond, std::vector<Domain::Search::MapSearchResult>& results,
                               size_t limit) const;
    bool matchesFuzzy(const std::string& text, const std::string& query) const;
    bool matchesItem(const Domain::Item* item, MapSearchMode mode,
                     const std::string& query_lower, uint16_t search_id) const;
    void searchContainerItems(
        const Domain::Item* container,
        const Domain::Tile* tile,
        MapSearchMode mode,
        const std::string& query_lower,
        uint16_t search_id,
        std::vector<Domain::Search::MapSearchResult>& results,
        size_t limit) const;
    Domain::Search::MapSearchResult createResult(
        const Domain::Tile* tile, const Domain::Item* item) const;
    std::string toLower(const std::string& str) const;
    
    const Domain::ChunkedMap* map_ = nullptr;
    const ClientDataService* client_data_ = nullptr;
};

} // namespace Services
} // namespace MapEditor
