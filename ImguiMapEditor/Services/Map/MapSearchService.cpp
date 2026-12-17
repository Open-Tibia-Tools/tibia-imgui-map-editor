#include "MapSearchService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Creature.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <functional>
#include <unordered_set>

namespace MapEditor::Services {

std::vector<Domain::Search::MapSearchResult> MapSearchService::search(
    const std::string& query,
    MapSearchMode mode,
    bool search_items,
    bool search_creatures,
    size_t limit) const {
    
    std::vector<Domain::Search::MapSearchResult> results;
    
    if (!map_ || query.empty()) {
        return results;
    }
    
    std::string query_lower = toLower(query);
    uint16_t search_id = 0;
    
    // Parse ID for ID-based searches
    if (mode == MapSearchMode::ByServerId || mode == MapSearchMode::ByClientId) {
        try {
            search_id = static_cast<uint16_t>(std::stoi(query));
        } catch (...) {
            return results;  // Invalid ID
        }
    }
    
    // Iterate all tiles on the map
    map_->forEachTile([&](const Domain::Tile* tile) {
        if (!tile || results.size() >= limit) return;
        
        // Search items on tile
        if (search_items) {
            // Check ground
            if (auto* ground = tile->getGround()) {
                if (matchesItem(ground, mode, query_lower, search_id)) {
                    results.push_back(createResult(tile, ground));
                    if (results.size() >= limit) return;
                }
            }
            
            // Check stacked items
            for (const auto& item_ptr : tile->getItems()) {
                if (results.size() >= limit) return;
                auto* item = item_ptr.get();
                if (item && matchesItem(item, mode, query_lower, search_id)) {
                    results.push_back(createResult(tile, item));
                }
                
                // Search inside containers recursively
                if (item) {
                    searchContainerItems(item, tile, mode, query_lower, search_id, results, limit);
                }
            }
        }
        
        // Search creature on tile
        if (search_creatures && tile->hasCreature()) {
            auto* creature = tile->getCreature();
            if (creature && mode == MapSearchMode::ByName) {
                if (matchesFuzzy(creature->name, query_lower)) {
                    Domain::Search::MapSearchResult result;
                    result.position = tile->getPosition();
                    result.item_id = 0;
                    result.creature_name = creature->name;
                    result.display_name = creature->name;
                    result.info_line = "Creature";
                    results.push_back(result);
                }
            }
        }
    });
    
    return results;
}

MapSearchService::MultiQuery MapSearchService::prepareMultiQuery(
    const std::string& query, bool search_items, bool search_creatures) const {
    MultiQuery q;
    q.query_lower = toLower(query);
    q.search_items = search_items;
    q.search_creatures = search_creatures;
    try {
        const int parsed = std::stoi(query);
        if (parsed >= 0 && parsed <= 65535) {
            q.search_id = static_cast<uint16_t>(parsed);
            q.is_numeric = true;
        }
    } catch (const std::exception&) {}
    return q;
}

void MapSearchService::searchChunkMulti(
    const Domain::Chunk& chunk, const MultiQuery& q,
    std::unordered_set<uint64_t>& seen,
    std::vector<Domain::Search::MapSearchResult>& results,
    size_t limit) const {

    chunk.forEachTile([&](const Domain::Tile* tile) {
        if (!tile || results.size() >= limit) return;

        std::function<void(const Domain::Item*, bool)> checkAndAdd;
        checkAndAdd = [&](const Domain::Item* item, bool in_container) {
            if (!item || results.size() >= limit) return;

            const Domain::ItemType* type = item->getType();
            uint64_t key = (static_cast<uint64_t>(tile->getPosition().pack()) << 16) | item->getServerId();
            if (seen.count(key)) return;

            bool match = false;
            if (q.is_numeric) {
                if (item->getServerId() == q.search_id) match = true;
                else if (type && type->client_id == q.search_id) match = true;
            }
            if (!match && type && !type->name.empty()) {
                match = matchesFuzzy(type->name, q.query_lower);
            }

            if (match) {
                seen.insert(key);
                Domain::Search::MapSearchResult result;
                result.position = tile->getPosition();
                result.item_id = item->getServerId();
                result.display_name = type && !type->name.empty() ? type->name : std::format("Item {}", item->getServerId());
                result.info_line = std::format("ID: {}", item->getServerId());
                result.is_in_container = in_container;
                results.push_back(std::move(result));
            }

            for (const auto& child : item->getContainerItems()) {
                if (results.size() >= limit) return;
                checkAndAdd(child.get(), true);
            }
        };

        if (q.search_items) {
            if (auto* ground = tile->getGround()) checkAndAdd(ground, false);
            for (const auto& item_ptr : tile->getItems()) {
                if (results.size() >= limit) return;
                checkAndAdd(item_ptr.get(), false);
            }
        }

        if (q.search_creatures && tile->hasCreature()) {
            auto* creature = tile->getCreature();
            if (creature && matchesFuzzy(creature->name, q.query_lower)) {
                Domain::Search::MapSearchResult result;
                result.position = tile->getPosition();
                result.item_id = 0;
                result.creature_name = creature->name;
                result.display_name = creature->name;
                result.info_line = "Creature";
                results.push_back(result);
            }
        }
    });
}

std::vector<Domain::Search::MapSearchResult> MapSearchService::searchMulti(
    const std::string& query, bool search_items, bool search_creatures, size_t limit) const {

    std::vector<Domain::Search::MapSearchResult> results;
    if (!map_ || query.empty()) return results;

    const MultiQuery q = prepareMultiQuery(query, search_items, search_creatures);
    std::unordered_set<uint64_t> seen;
    map_->forEachChunk([&](const Domain::Chunk* chunk, int) {
        if (chunk && results.size() < limit) {
            searchChunkMulti(*chunk, q, seen, results, limit);
        }
    });
    return results;
}

bool MapSearchService::matchesItem(const Domain::Item* item, MapSearchMode mode,
                                    const std::string& query_lower, uint16_t search_id) const {
    if (!item) return false;

    const Domain::ItemType* type = item->getType();
    
    switch (mode) {
        case MapSearchMode::ByServerId:
            return item->getServerId() == search_id;
            
        case MapSearchMode::ByClientId:
            return type && type->client_id == search_id;
            
        case MapSearchMode::ByName:
        default:
            return type && !type->name.empty() && matchesFuzzy(type->name, query_lower);
    }
}

Domain::Search::MapSearchResult MapSearchService::createResult(
    const Domain::Tile* tile, const Domain::Item* item) const {
    
    Domain::Search::MapSearchResult result;
    result.position = tile->getPosition();
    result.item_id = item->getServerId();
    result.info_line = std::format("ID: {}", item->getServerId());

    const Domain::ItemType* type = item->getType();
    if (type && !type->name.empty()) {
        result.display_name = type->name;
    } else {
        result.display_name = "Item " + std::to_string(item->getServerId());
    }
    
    return result;
}

void MapSearchService::searchContainerItems(
    const Domain::Item* container,
    const Domain::Tile* tile,
    MapSearchMode mode,
    const std::string& query_lower,
    uint16_t search_id,
    std::vector<Domain::Search::MapSearchResult>& results,
    size_t limit) const {
    
    for (const auto& item_ptr : container->getContainerItems()) {
        if (results.size() >= limit) return;
        auto* item = item_ptr.get();
        if (item && matchesItem(item, mode, query_lower, search_id)) {
            auto result = createResult(tile, item);
            result.is_in_container = true;  // Mark as found inside container
            results.push_back(result);
        }
        // Recursive search for nested containers
        if (item) {
            searchContainerItems(item, tile, mode, query_lower, search_id, results, limit);
        }
    }
}

bool MapSearchService::matchesFuzzy(const std::string& text, 
                                     const std::string& query) const {
    std::string text_lower = toLower(text);
    return text_lower.find(query) != std::string::npos;
}

std::string MapSearchService::toLower(const std::string& str) const {
    std::string result = str;
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return result;
}

// searchItemDatabase() is implemented in MapSearchItemDb.cpp

std::vector<Domain::Search::MapSearchResult> MapSearchService::searchByUnique(size_t limit) const {
    return searchByCondition(SearchCondition::Unique, limit);
}

std::vector<Domain::Search::MapSearchResult> MapSearchService::searchByAction(size_t limit) const {
    return searchByCondition(SearchCondition::Action, limit);
}

std::vector<Domain::Search::MapSearchResult> MapSearchService::searchByContainer(size_t limit) const {
    return searchByCondition(SearchCondition::Container, limit);
}

std::vector<Domain::Search::MapSearchResult> MapSearchService::searchByWriteable(size_t limit) const {
    return searchByCondition(SearchCondition::Writeable, limit);
}

MapSearchService::SearchMatch MapSearchService::evaluateSearchCondition(const Domain::Item* item, SearchCondition cond) const {
    SearchMatch m;
    const Domain::ItemType* type = item->getType();

    std::string type_name;
    if (type && !type->name.empty())
        type_name = type->name;
    else
        type_name = std::format("Item {}", item->getServerId());

    switch (cond) {
        case SearchCondition::Unique:
            if (item->getUniqueId() > 0) {
                m.matches = true;
                m.displayName = type_name;
                m.infoLine = std::format("UID: {}", item->getUniqueId());
            }
            break;
        case SearchCondition::Action:
            if (item->getActionId() > 0) {
                m.matches = true;
                m.displayName = type_name;
                m.infoLine = std::format("AID: {}", item->getActionId());
            }
            break;
        case SearchCondition::Container:
            if (item->isContainer()) {
                m.matches = true;
                m.displayName = type_name;
                size_t count = item->getContainerItems().size();
                m.infoLine = std::format("Container ({} item{})", count, count == 1 ? "" : "s");
            }
            break;
        case SearchCondition::Writeable:
            if (!item->getText().empty()) {
                m.matches = true;
                m.displayName = type_name;
                auto text = item->getText();
                std::replace(text.begin(), text.end(), '\r', ' ');
                std::replace(text.begin(), text.end(), '\n', ' ');
                std::string truncated = text.length() > 60 ? text.substr(0, 60) + "..." : text;
                m.infoLine = std::format("Text: {}", truncated);
            }
            break;
    }

    return m;
}

void MapSearchService::searchChunkByCondition(
    const Domain::Chunk& chunk, SearchCondition cond,
    std::vector<Domain::Search::MapSearchResult>& results,
    size_t limit) const {

    chunk.forEachTile([&](const Domain::Tile* tile) {
        if (!tile || results.size() >= limit) return;

        auto processItem = [&](const Domain::Item* item, bool in_container) {
            if (!item || results.size() >= limit) return;

            auto match = evaluateSearchCondition(item, cond);
            if (match.matches) {
                Domain::Search::MapSearchResult result;
                result.position = tile->getPosition();
                result.item_id = item->getServerId();
                result.display_name = std::move(match.displayName);
                result.info_line = std::move(match.infoLine);
                result.is_in_container = in_container;
                results.push_back(std::move(result));
            }

            if (item->isContainer() && results.size() < limit) {
                processContainerItems(item, tile, cond, results, limit);
            }
        };

        if (auto* ground = tile->getGround()) {
            processItem(ground, false);
        }
        for (const auto& item_ptr : tile->getItems()) {
            if (results.size() >= limit) return;
            processItem(item_ptr.get(), false);
        }
    });
}

std::vector<Domain::Search::MapSearchResult> MapSearchService::searchByCondition(SearchCondition cond, size_t limit) const {
    std::vector<Domain::Search::MapSearchResult> results;
    if (!map_) return results;

    map_->forEachChunk([&](const Domain::Chunk* chunk, int) {
        if (chunk && results.size() < limit) {
            searchChunkByCondition(*chunk, cond, results, limit);
        }
    });

    return results;
}

void MapSearchService::processContainerItems(
    const Domain::Item* container, const Domain::Tile* tile,
    SearchCondition cond, std::vector<Domain::Search::MapSearchResult>& results,
    size_t limit) const {

    for (const auto& child : container->getContainerItems()) {
        if (results.size() >= limit) return;
        const Domain::Item* item = child.get();
        if (!item) continue;

        auto match = evaluateSearchCondition(item, cond);
        if (match.matches) {
            Domain::Search::MapSearchResult result;
            result.position = tile->getPosition();
            result.item_id = item->getServerId();
            result.display_name = std::move(match.displayName);
            result.info_line = std::move(match.infoLine);
            result.is_in_container = true;
            results.push_back(std::move(result));
        }

        if (item->isContainer() && results.size() < limit) {
            processContainerItems(item, tile, cond, results, limit);
        }
    }
}

} // namespace MapEditor::Services
