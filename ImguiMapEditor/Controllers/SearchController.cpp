#include "Controllers/SearchController.h"
#include "Services/ClientDataService.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "UI/Dialogs/AdvancedSearchDialog.h"
#include "UI/Widgets/SearchResultsWidget.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Search/MapSearchResult.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <spdlog/spdlog.h>
namespace MapEditor {
namespace AppLogic {

static void sortResultsByName(std::vector<Domain::Search::MapSearchResult>& results) {
    std::sort(results.begin(), results.end(),
        [](const auto& a, const auto& b) {
            return std::lexicographical_compare(
                a.display_name.begin(), a.display_name.end(),
                b.display_name.begin(), b.display_name.end(),
                [](unsigned char ca, unsigned char cb) {
                    return std::tolower(ca) < std::tolower(cb);
                });
        });
}

SearchController::SearchController()
    : advanced_search_dialog_(std::make_unique<UI::AdvancedSearchDialog>()),
      search_results_widget_(std::make_unique<UI::SearchResultsWidget>()) {}

SearchController::~SearchController() = default;

UI::AdvancedSearchDialog* SearchController::getAdvancedSearchDialog() const { return advanced_search_dialog_.get(); }
UI::SearchResultsWidget* SearchController::getSearchResultsWidget() const { return search_results_widget_.get(); }

std::vector<SearchController::ChunkRef> SearchController::collectChunks(
    const Domain::ChunkedMap& map) const {
    std::vector<ChunkRef> chunks;
    map.forEachChunk([&](const Domain::Chunk* chunk, int z) {
        if (!chunk) return;
        chunks.push_back(ChunkRef{
            chunk->world_x >> 5,
            chunk->world_y >> 5,
            static_cast<int16_t>(z),
        });
    });
    return chunks;
}

void SearchController::startConditionSearch(
    Services::MapSearchService::SearchCondition cond, size_t limit) {
    if (!map_search_service_ || active_search_.has_value()) return;
    const auto* map = map_search_service_->getMapAddr();
    if (!map) return;

    ActiveSearch state;
    state.map = map;
    state.chunks = collectChunks(*map);
    state.limit = limit;
    state.is_multi = false;
    state.condition = cond;
    active_search_ = std::move(state);
}

void SearchController::onMapLoaded(
    Domain::ChunkedMap* map,
    Services::ClientDataService* client_data,
    Services::SpriteManager* sprite_manager,
    Services::ViewSettings* view_settings
) {
    cancelAsyncSearch();

    if (map_search_service_) {
        map_search_service_->setMap(map);
    }

    if (!client_data) return;

    if (!map_search_service_) {
        map_search_service_ = std::make_unique<Services::MapSearchService>();
        search_results_widget_->setMapSearchService(map_search_service_.get());
        advanced_search_dialog_->setMapSearchService(map_search_service_.get());
        advanced_search_dialog_->setSearchResultsWidget(search_results_widget_.get());
    }

    map_search_service_->setClientData(client_data);
    if (map) map_search_service_->setMap(map);

    search_results_widget_->setClientData(client_data);
    search_results_widget_->setSpriteManager(sprite_manager);

    advanced_search_dialog_->setClientDataService(client_data);
    advanced_search_dialog_->setSpriteManager(sprite_manager);

    if (view_settings) {
        advanced_search_dialog_->setShowSearchResultsToggle(&view_settings->show_search_results);
    }

    search_results_widget_->setSearchAsyncCallback(
        [this](const std::string& query, bool search_items, bool search_creatures) {
            searchTextAsync(query, search_items, search_creatures);
        });

    current_client_data_ = client_data;
}

void SearchController::searchUniqueAsync() {
    startConditionSearch(Services::MapSearchService::SearchCondition::Unique);
}
void SearchController::searchActionAsync() {
    startConditionSearch(Services::MapSearchService::SearchCondition::Action);
}
void SearchController::searchContainerAsync() {
    startConditionSearch(Services::MapSearchService::SearchCondition::Container);
}
void SearchController::searchWriteableAsync() {
    startConditionSearch(Services::MapSearchService::SearchCondition::Writeable);
}

void SearchController::searchTextAsync(const std::string& query, bool search_items, bool search_creatures) {
    if (!map_search_service_ || query.empty()) return;

    if (active_search_.has_value()) {
        pending_text_search_ = PendingTextSearch{query, search_items, search_creatures};
        return;
    }

    const auto* map = map_search_service_->getMapAddr();
    if (!map) return;

    ActiveSearch state;
    state.map = map;
    state.chunks = collectChunks(*map);
    state.limit = 100000;
    state.is_multi = true;
    state.multi_query = map_search_service_->prepareMultiQuery(query, search_items, search_creatures);
    active_search_ = std::move(state);
}

void SearchController::forgetSessionMap(const Domain::ChunkedMap* map) {
    if (active_search_ && active_search_->map == map) {
        cancelAsyncSearch();
    }
    if (search_results_widget_) {
        search_results_widget_->forgetMap(map);
    }
}

void SearchController::cancelAsyncSearch() {
    active_search_.reset();
    pending_text_search_.reset();
}

void SearchController::finishActiveSearch() {
    auto state = std::move(*active_search_);
    active_search_.reset();

    const Domain::ChunkedMap* current_map = map_search_service_ ? map_search_service_->getMapAddr() : nullptr;
    if (state.map == current_map) {
        sortResultsByName(state.results);
        if (search_results_widget_) {
            search_results_widget_->setResults(state.results);
        }
    }

    if (pending_text_search_) {
        auto pending = std::move(*pending_text_search_);
        pending_text_search_.reset();
        searchTextAsync(pending.query, pending.search_items, pending.search_creatures);
    }
}

void SearchController::processAsyncSearch() {
    if (!active_search_ || !map_search_service_) return;

    auto& state = *active_search_;
    const Domain::ChunkedMap* current_map = map_search_service_->getMapAddr();
    if (!current_map || state.map != current_map) {
        cancelAsyncSearch();
        return;
    }

    constexpr auto kFrameBudget = std::chrono::milliseconds(4);
    const auto start = std::chrono::steady_clock::now();

    while (state.next_index < state.chunks.size() && state.results.size() < state.limit) {
        const auto& ref = state.chunks[state.next_index++];
        if (const auto* chunk = current_map->getChunk(ref.cx, ref.cy, ref.z)) {
            if (state.is_multi) {
                map_search_service_->searchChunkMulti(
                    *chunk, state.multi_query, state.seen, state.results, state.limit);
            } else {
                map_search_service_->searchChunkByCondition(
                    *chunk, state.condition, state.results, state.limit);
            }
        }
        if (std::chrono::steady_clock::now() - start >= kFrameBudget) {
            break;
        }
    }

    if (state.next_index >= state.chunks.size() || state.results.size() >= state.limit) {
        finishActiveSearch();
    }
}

} // namespace AppLogic
} // namespace MapEditor
