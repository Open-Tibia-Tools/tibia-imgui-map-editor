#pragma once
#include "Services/Map/MapSearchService.h"
#include "Services/ViewSettings.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_set>
#include <vector>

namespace MapEditor {

namespace Domain {
namespace Search { struct MapSearchResult; }
}

namespace UI {
class AdvancedSearchDialog;
class SearchResultsWidget;
}

namespace Services {
    class ClientDataService;
    class SpriteManager;
}

namespace Domain {
    class ChunkedMap;
}

namespace AppLogic {

/**
 * Orchestrates search functionality, managing search services and UI widgets.
 *
 * Incremental searches ("Async" API) scan populated chunks incrementally on the
 * main thread within a per-frame time budget inside processAsyncSearch().
 * Because all ChunkedMap reads stay on the main thread, searches are completely
 * free of data races against live edits, undo/redo, and tab closing, and can be
 * cancelled instantaneously without blocking.
 */
class SearchController {
public:
    SearchController();
    ~SearchController();

    /**
     * Update search components when a map is loaded.
     * Wires services with the new map and client data.
     */
    void onMapLoaded(
        Domain::ChunkedMap* map,
        Services::ClientDataService* client_data,
        Services::SpriteManager* sprite_manager,
        Services::ViewSettings* view_settings
    );

    /** Launch async map-wide search for items with unique ID. */
    void searchUniqueAsync();

    /** Launch async map-wide search for items with action ID. */
    void searchActionAsync();

    /** Launch async map-wide search for container items. */
    void searchContainerAsync();

    /** Launch async map-wide search for writeable items. */
    void searchWriteableAsync();

    /** Launch async text-based search (name or ID) with smart mode detection. */
    void searchTextAsync(const std::string& query, bool search_items, bool search_creatures);

    /** Process completed async search results. Must be called each frame from the main thread. */
    void processAsyncSearch();

    /** Cancel any in-flight async search. Blocks until the background task finishes. */
    void cancelAsyncSearch();

    /** Remove cached results for a session about to be destroyed. */
    void forgetSessionMap(const Domain::ChunkedMap* map);

    // Accessors for UI components (needed for rendering and callbacks)
    UI::AdvancedSearchDialog* getAdvancedSearchDialog() const;
    UI::SearchResultsWidget* getSearchResultsWidget() const;

private:
    struct ChunkRef {
        int32_t cx = 0;
        int32_t cy = 0;
        int16_t z = 0;
    };

    struct ActiveSearch {
        const Domain::ChunkedMap* map = nullptr;
        std::vector<ChunkRef> chunks;
        size_t next_index = 0;
        size_t limit = 100000;
        std::vector<Domain::Search::MapSearchResult> results;
        std::unordered_set<uint64_t> seen;
        bool is_multi = false;
        Services::MapSearchService::MultiQuery multi_query;
        Services::MapSearchService::SearchCondition condition =
            Services::MapSearchService::SearchCondition::Unique;
    };

    void startConditionSearch(Services::MapSearchService::SearchCondition cond,
                              size_t limit = 100000);
    std::vector<ChunkRef> collectChunks(const Domain::ChunkedMap& map) const;
    void finishActiveSearch();

    // UI Components (unique_ptr to allow forward declarations in header)
    std::unique_ptr<UI::AdvancedSearchDialog> advanced_search_dialog_;
    std::unique_ptr<UI::SearchResultsWidget> search_results_widget_;

    // Services
    std::unique_ptr<Services::MapSearchService> map_search_service_;

    // State tracking
    Services::ClientDataService* current_client_data_ = nullptr;

    // Active incremental search (main-thread time-sliced)
    std::optional<ActiveSearch> active_search_;

    // Pending search queue (stored when a new query arrives while one is running)
    struct PendingTextSearch {
        std::string query;
        bool search_items = true;
        bool search_creatures = true;
    };
    std::optional<PendingTextSearch> pending_text_search_;
};

} // namespace AppLogic
} // namespace MapEditor
