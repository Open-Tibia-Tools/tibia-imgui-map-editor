#include "Services/GamePreview/PreviewPathfinder.h"

#include "Domain/ChunkedMap.h"
#include "Services/ClientDataService.h"
#include "Services/GamePreview/TileTraversalRules.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <queue>
#include <unordered_map>
#include <unordered_set>

namespace MapEditor::Services::GamePreview {
namespace {

constexpr size_t kMaxPathSteps = 127;

struct QueueEntry {
    float f = 0.0f;
    float g = 0.0f;
    uint64_t packed = 0;
    Domain::Position pos{};

    bool operator>(const QueueEntry& other) const noexcept {
        return f > other.f;
    }
};

struct ParentEntry {
    uint64_t prev_packed = 0;
    uint8_t dir = 0;
};

int chebyshevDistance(const Domain::Position& a, const Domain::Position& b) noexcept {
    return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y));
}

float euclideanHeuristic(const Domain::Position& a, const Domain::Position& b) noexcept {
    const float dx = static_cast<float>(b.x - a.x);
    const float dy = static_cast<float>(b.y - a.y);
    return std::sqrt(dx * dx + dy * dy);
}

std::vector<uint8_t> reconstructPath(
    uint64_t start_packed,
    uint64_t end_packed,
    const std::unordered_map<uint64_t, ParentEntry>& parents) {
    std::vector<uint8_t> path;
    uint64_t cur = end_packed;
    while (cur != start_packed) {
        auto it = parents.find(cur);
        if (it == parents.end()) break;
        path.push_back(it->second.dir);
        cur = it->second.prev_packed;
    }
    std::reverse(path.begin(), path.end());
    if (path.size() > kMaxPathSteps) {
        path.resize(kMaxPathSteps);
    }
    return path;
}

} // namespace

std::vector<uint8_t> findPath(
    const Domain::ChunkedMap& map,
    const Domain::Position& start,
    const Domain::Position& goal,
    const ClientDataService* client_data,
    const std::unordered_set<uint64_t>& opened_preview_tiles,
    bool no_clip,
    int max_dist_from_goal,
    int max_nodes) {
    if (start.z != goal.z) return {};
    if (chebyshevDistance(start, goal) <= max_dist_from_goal) return {};
    if (!no_clip && max_dist_from_goal == 0 &&
        !isTileWalkable(map, goal, client_data, opened_preview_tiles, true)) {
        return {};
    }

    const uint64_t start_packed = packTilePos(start);
    std::priority_queue<QueueEntry, std::vector<QueueEntry>, std::greater<QueueEntry>> open;
    std::unordered_map<uint64_t, float> best_g;
    std::unordered_map<uint64_t, ParentEntry> parents;
    std::unordered_set<uint64_t> closed;

    best_g[start_packed] = 0.0f;
    open.push(QueueEntry{euclideanHeuristic(start, goal), 0.0f, start_packed, start});

    int expanded = 0;
    while (!open.empty() && expanded < max_nodes) {
        const QueueEntry current = open.top();
        open.pop();

        if (!closed.insert(current.packed).second) {
            continue;
        }
        if (chebyshevDistance(current.pos, goal) <= max_dist_from_goal) {
            return reconstructPath(start_packed, current.packed, parents);
        }
        ++expanded;

        for (uint8_t dir = 0; dir < 8; ++dir) {
            int dx = 0;
            int dy = 0;
            directionDelta(dir, dx, dy);
            const Domain::Position next{current.pos.x + dx, current.pos.y + dy, current.pos.z};
            if (!next.isValid()) continue;

            const uint64_t next_packed = packTilePos(next);
            if (closed.contains(next_packed)) continue;

            const bool is_goal = (next == goal);
            if (!no_clip) {
                if (!isTileWalkable(map, next, client_data, opened_preview_tiles, true)) {
                    continue;
                }
                if (!is_goal && !isTilePathable(map, next, client_data, opened_preview_tiles)) {
                    continue;
                }
            }

            const float ground_speed =
                no_clip ? 150.0f : static_cast<float>(getGroundSpeed(map.getTile(next), client_data));
            const float step_cost =
                (ground_speed * (isDiagonalDirection(dir) ? 3.0f : 1.0f)) / 100.0f;
            const float tentative_g = current.g + step_cost;

            auto it = best_g.find(next_packed);
            if (it != best_g.end() && tentative_g >= it->second) {
                continue;
            }

            best_g[next_packed] = tentative_g;
            parents[next_packed] = ParentEntry{current.packed, dir};
            open.push(QueueEntry{tentative_g + euclideanHeuristic(next, goal), tentative_g, next_packed, next});
        }
    }

    return {};
}

} // namespace MapEditor::Services::GamePreview
