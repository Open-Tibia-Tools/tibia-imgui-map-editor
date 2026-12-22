#pragma once
#include "Position.h"
#include <algorithm>
#include <string>
#include <vector>
#include <cstdint>

namespace MapEditor {
namespace Domain {

struct House {
    uint32_t id = 0;
    std::string name;
    Position entry_position;
    uint32_t rent = 0;
    uint32_t town_id = 0;
    bool is_guildhall = false;
    uint32_t client_id = 0;
    int32_t beds = -1;
    std::vector<Position> tiles;

    House(uint32_t house_id) : id(house_id) {}

    bool addTile(const Position& pos) {
        if (std::find(tiles.begin(), tiles.end(), pos) != tiles.end()) {
            return false;
        }
        tiles.push_back(pos);
        return true;
    }

    bool removeTile(const Position& pos) {
        return std::erase(tiles, pos) > 0;
    }
};

} // namespace Domain
} // namespace MapEditor
