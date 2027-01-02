#include "HouseXmlReader.h"
#include "Domain/Tile.h"
#include "Utils/PathUtf8.h"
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

    const std::string path_utf8 = Utils::fromUtf8Path(path);
    auto pushWarn = [&](std::string msg) {
        spdlog::warn("{}", msg);
        result.warnings.push_back(std::move(msg));
    };

    for (pugi::xml_node houseNode : root.children("house")) {
        const pugi::xml_attribute id_attr = houseNode.attribute("houseid");
        const auto parsed_id = id_attr ? parseInteger<uint32_t>(id_attr.value()) : std::nullopt;
        if (!parsed_id || *parsed_id == 0u) {
            pushWarn(std::format("HouseXmlReader: Skipping house with invalid houseid '{}' in '{}'",
                                 id_attr ? id_attr.value() : "<missing>", path_utf8));
            continue;
        }
        const uint32_t id = *parsed_id;

        uint32_t town_id = 0u;
        const pugi::xml_attribute town_attr = houseNode.attribute("townid");
        if (town_attr) {
            if (const auto parsed_town = parseInteger<uint32_t>(town_attr.value())) {
                town_id = *parsed_town;
            } else {
                pushWarn(std::format("HouseXmlReader: House {} has malformed townid '{}' in '{}'; defaulting to 0",
                                     id, town_attr.value(), path_utf8));
            }
        }
        if (!town_attr || town_id == 0u) {
            // Preserve valid houses with missing/zero townid (e.g., 1098-house.xml)
            // instead of silently dropping them.
            spdlog::warn("House {} has missing or zero townid; preserving XML entry", id);
        }

        auto* house = map.getMutableHouse(id);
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

        uint32_t rent = 0u;
        if (const pugi::xml_attribute rent_attr = houseNode.attribute("rent")) {
            if (const auto parsed_rent = parseInteger<uint32_t>(rent_attr.value())) {
                rent = *parsed_rent;
            } else {
                pushWarn(std::format("HouseXmlReader: House {} has malformed rent '{}' in '{}'; defaulting to 0",
                                     id, rent_attr.value(), path_utf8));
            }
        }
        house->rent = rent;
        house->town_id = town_id;
        house->is_guildhall = houseNode.attribute("guildhall").as_bool();

        uint32_t client_id = 0u;
        if (const pugi::xml_attribute cid_attr = houseNode.attribute("clientid")) {
            if (const auto parsed_cid = parseInteger<uint32_t>(cid_attr.value())) {
                client_id = *parsed_cid;
            } else {
                pushWarn(std::format("HouseXmlReader: House {} has malformed clientid '{}' in '{}'; defaulting to 0",
                                     id, cid_attr.value(), path_utf8));
            }
        }
        house->client_id = client_id;

        if (const pugi::xml_attribute beds_attr = houseNode.attribute("beds")) {
            if (const auto parsed_beds = parseInteger<int32_t>(beds_attr.value())) {
                house->beds = *parsed_beds >= 0 ? *parsed_beds : -1;
            } else {
                pushWarn(std::format("HouseXmlReader: House {} has malformed beds '{}' in '{}'; ignoring",
                                     id, beds_attr.value(), path_utf8));
                house->beds = -1;
            }
        } else {
            house->beds = -1;
        }

        const pugi::xml_attribute ex_attr = houseNode.attribute("entryx");
        const pugi::xml_attribute ey_attr = houseNode.attribute("entryy");
        const pugi::xml_attribute ez_attr = houseNode.attribute("entryz");
        if (ex_attr || ey_attr || ez_attr) {
            const auto ex = ex_attr ? parseInteger<int32_t>(ex_attr.value()) : std::nullopt;
            const auto ey = ey_attr ? parseInteger<int32_t>(ey_attr.value()) : std::nullopt;
            const auto ez = ez_attr ? parseInteger<int32_t>(ez_attr.value()) : std::nullopt;
            if (!ex || !ey || !ez) {
                pushWarn(std::format("HouseXmlReader: House {} has malformed entry position ('{}','{}','{}') in '{}'",
                                     id, ex_attr ? ex_attr.value() : "",
                                     ey_attr ? ey_attr.value() : "",
                                     ez_attr ? ez_attr.value() : "", path_utf8));
            } else if (*ex > 0 && *ey > 0 && *ez >= 0 && *ez <= 15) {
                house->entry_position = Domain::Position{
                    *ex,
                    *ey,
                    static_cast<int16_t>(*ez)
                };
                if (Domain::Tile* entry_tile = map.getTile(house->entry_position)) {
                    entry_tile->addHouseExitId(house->id);
                } else {
                    spdlog::warn("House {} exit at ({}, {}, {}) has no tile in map",
                                 house->id, house->entry_position.x,
                                 house->entry_position.y, house->entry_position.z);
                }
            }
        }

        result.houses_loaded++;
    }

    result.success = true;
    return result;
}

} // namespace IO
} // namespace MapEditor
