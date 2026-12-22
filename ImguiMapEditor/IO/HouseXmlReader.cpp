#include "HouseXmlReader.h"
#include "Domain/Tile.h"
#include "XmlUtils.h"
#include <format>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace IO {

HouseXmlReader::Result HouseXmlReader::read(const std::filesystem::path& path, Domain::ChunkedMap& map) {
    Result result;
    pugi::xml_document doc;

    pugi::xml_node root = XmlUtils::loadXmlFile(path, "houses", doc, result.error);
    if (!root) {
        return result;
    }

    for (pugi::xml_node houseNode : root.children("house")) {
        const uint32_t id = houseNode.attribute("houseid").as_uint();
        if (id == 0) continue;

        const pugi::xml_attribute town_attr = houseNode.attribute("townid");
        const uint32_t town_id = town_attr ? town_attr.as_uint() : 0u;
        if (!town_attr || town_id == 0) {
            // Preserve valid houses with missing/zero townid (e.g., 1098-house.xml)
            // instead of silently dropping them.
            spdlog::warn("House {} has missing or zero townid; preserving XML entry", id);
        }

        auto* house = map.getHouse(id);
        if (!house) {
            auto new_house = std::make_unique<Domain::House>(id);
            house = new_house.get();
            map.addHouse(std::move(new_house));
        }

        if (const pugi::xml_attribute name_attr = houseNode.attribute("name")) {
            house->name = name_attr.as_string();
        } else if (house->name.empty()) {
            house->name = std::format("House #{}", id);
        }

        house->rent = houseNode.attribute("rent").as_uint();
        house->town_id = town_id;
        house->is_guildhall = houseNode.attribute("guildhall").as_bool();
        house->client_id = houseNode.attribute("clientid").as_uint();

        if (const pugi::xml_attribute beds_attr = houseNode.attribute("beds")) {
            const int raw_beds = beds_attr.as_int(-1);
            house->beds = raw_beds >= 0 ? static_cast<int32_t>(raw_beds) : -1;
        } else {
            house->beds = -1;
        }

        const int entry_x = houseNode.attribute("entryx").as_int();
        const int entry_y = houseNode.attribute("entryy").as_int();
        const int entry_z = houseNode.attribute("entryz").as_int();
        if (entry_x > 0 && entry_y > 0 && entry_z >= 0 && entry_z <= 15) {
            house->entry_position = Domain::Position{
                static_cast<int32_t>(entry_x),
                static_cast<int32_t>(entry_y),
                static_cast<int16_t>(entry_z)
            };
            if (Domain::Tile* entry_tile = map.getTile(house->entry_position)) {
                entry_tile->addHouseExitId(house->id);
            } else {
                spdlog::warn("House {} exit at ({}, {}, {}) has no tile in map",
                             house->id, house->entry_position.x,
                             house->entry_position.y, house->entry_position.z);
            }
        }

        result.houses_loaded++;
    }

    result.success = true;
    return result;
}

} // namespace IO
} // namespace MapEditor
