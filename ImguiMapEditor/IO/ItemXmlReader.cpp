#include "ItemXmlReader.h"
#include "XmlUtils.h"
#include <spdlog/spdlog.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <optional>
#include <string_view>

namespace MapEditor::IO {

namespace {

std::string_view trimAscii(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
        text.remove_suffix(1);
    }
    return text;
}

template <typename T>
std::optional<T> parseIntSafe(std::string_view raw) {
    const auto text = trimAscii(raw);
    if (text.empty()) return std::nullopt;
    T value{};
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

std::optional<float> parseFloatSafe(std::string_view raw) {
    const auto text = trimAscii(raw);
    if (text.empty()) return std::nullopt;
    float value = 0.0f;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

bool parseBoolStr(const std::string& value) {
    std::string lowered = value;
    std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lowered == "1" || lowered == "true";
}

} // namespace

ItemXmlResult ItemXmlReader::load(const std::filesystem::path& xml_path) {
    ItemXmlResult result;
    pugi::xml_document doc;

    pugi::xml_node rootNode = XmlUtils::loadXmlFile(xml_path, "items", doc, result.error);
    if (!rootNode) {
        return result;
    }

    for (pugi::xml_node itemNode : rootNode.children("item")) {
        if (auto attr = itemNode.attribute("id")) {
            const uint32_t id = attr.as_uint();
            if (id <= 65535u) {
                parseItemNode(itemNode, static_cast<uint16_t>(id), result.items, result.warnings);
                result.items_loaded++;
            } else {
                result.warnings.push_back("Item id out of uint16 range: " + std::to_string(id));
            }
        } else if (auto fromAttr = itemNode.attribute("fromid")) {
            if (auto toAttr = itemNode.attribute("toid")) {
                uint32_t fromId = std::min<uint32_t>(fromAttr.as_uint(), 65535u);
                uint32_t toId = std::min<uint32_t>(toAttr.as_uint(), 65535u);
                if (fromId > toId) {
                    result.warnings.push_back("Inverted fromid/toid range (" + std::to_string(fromId) +
                                              " > " + std::to_string(toId) + "), swapping");
                    std::swap(fromId, toId);
                }
                for (uint32_t currentId = fromId; currentId <= toId; ++currentId) {
                    parseItemNode(itemNode, static_cast<uint16_t>(currentId), result.items, result.warnings);
                    result.items_loaded++;
                }
            } else {
                result.warnings.push_back("Item node with fromid missing toid at offset " +
                                          std::to_string(itemNode.offset_debug()));
            }
        } else if (auto fromClientAttr = itemNode.attribute("fromclientid")) {
            if (auto toClientAttr = itemNode.attribute("toclientid")) {
                uint32_t fromCid = std::min<uint32_t>(fromClientAttr.as_uint(), 65535u);
                uint32_t toCid = std::min<uint32_t>(toClientAttr.as_uint(), 65535u);
                if (fromCid > toCid) {
                    result.warnings.push_back("Inverted fromclientid/toclientid range (" +
                                              std::to_string(fromCid) + " > " + std::to_string(toCid) +
                                              "), swapping");
                    std::swap(fromCid, toCid);
                }
                for (uint32_t currentCid = fromCid; currentCid <= toCid; ++currentCid) {
                    const size_t prevSize = result.items.size();
                    parseItemNode(itemNode, 0, result.items, result.warnings);
                    if (result.items.size() > prevSize) {
                        result.items.back().client_id = currentCid;
                    }
                    result.items_loaded++;
                }
            } else {
                result.warnings.push_back("Item node with fromclientid missing toclientid at offset " +
                                          std::to_string(itemNode.offset_debug()));
            }
        } else {
            result.warnings.push_back("Item node missing id, fromid, or fromclientid at offset " +
                                      std::to_string(itemNode.offset_debug()));
        }
    }

    result.success = true;
    spdlog::info("[ItemXmlReader] Loaded {} override fragments from XML", result.items_loaded);
    return result;
}

void ItemXmlReader::parseItemNode(
    const pugi::xml_node& itemNode,
    uint16_t id,
    std::vector<XmlItemFragment>& items,
    std::vector<std::string>& warnings) {

    XmlItemFragment item;
    item.server_id = id;

    if (auto attr = itemNode.attribute("name")) {
        item.name = attr.as_string();
    }
    if (auto attr = itemNode.attribute("article")) {
        item.article = attr.as_string();
    }
    if (auto attr = itemNode.attribute("editorsuffix")) {
        item.editor_suffix = attr.as_string();
    }
    if (auto attr = itemNode.attribute("clientid")) {
        item.client_id = static_cast<uint16_t>(attr.as_uint());
    } else if (auto attr = itemNode.attribute("client_id")) {
        item.client_id = static_cast<uint16_t>(attr.as_uint());
    } else if (auto attr = itemNode.attribute("clientId")) {
        item.client_id = static_cast<uint16_t>(attr.as_uint());
    }

    parseAttributes(itemNode, item, warnings);
    items.push_back(std::move(item));
}

void ItemXmlReader::parseAttributes(
    const pugi::xml_node& itemNode,
    XmlItemFragment& item,
    std::vector<std::string>& warnings) {
    auto warnBadNum = [&](const std::string& key, const std::string& val) {
        if (!trimAscii(val).empty()) {
            warnings.push_back("Item " + std::to_string(item.server_id) +
                               ": invalid numeric attribute '" + key + "'='" + val + "'");
        }
    };
    for (pugi::xml_node attrNode : itemNode.children("attribute")) {
        pugi::xml_attribute keyAttr = attrNode.attribute("key");
        pugi::xml_attribute valAttr = attrNode.attribute("value");
        if (!keyAttr || !valAttr) continue;

        std::string key = keyAttr.as_string();
        std::transform(key.begin(), key.end(), key.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        std::string value = valAttr.as_string();

        if (key == "type") {
            std::transform(value.begin(), value.end(), value.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (value == "depot") item.item_type = Domain::ItemTypeEnum::Depot;
            else if (value == "mailbox") item.item_type = Domain::ItemTypeEnum::Mailbox;
            else if (value == "trashholder") item.item_type = Domain::ItemTypeEnum::TrashHolder;
            else if (value == "container") item.item_type = Domain::ItemTypeEnum::Container;
            else if (value == "door") item.item_type = Domain::ItemTypeEnum::Door;
            else if (value == "magicfield") item.item_type = Domain::ItemTypeEnum::MagicField;
            else if (value == "teleport") item.item_type = Domain::ItemTypeEnum::Teleport;
            else if (value == "bed") item.item_type = Domain::ItemTypeEnum::Bed;
            else if (value == "key") item.item_type = Domain::ItemTypeEnum::Key;
            else if (value == "podium") item.item_type = Domain::ItemTypeEnum::Podium;
        } else if (key == "description") {
            item.description = value;
        } else if (key == "clientid" || key == "client_id") {
            if (const auto v = parseIntSafe<uint32_t>(value)) item.client_id = *v;
            else warnBadNum(key, value);
        } else if (key == "weight") {
            if (const auto v = parseFloatSafe(value)) item.weight = *v / 100.0f;
            else warnBadNum(key, value);
        } else if (key == "armor") {
            if (const auto v = parseIntSafe<int16_t>(value)) item.armor = *v;
            else warnBadNum(key, value);
        } else if (key == "defense") {
            if (const auto v = parseIntSafe<int16_t>(value)) item.defense = *v;
            else warnBadNum(key, value);
        } else if (key == "attack") {
            if (const auto v = parseIntSafe<int16_t>(value)) item.attack = *v;
            else warnBadNum(key, value);
        } else if (key == "range" || key == "shootrange") {
            if (const auto v = parseIntSafe<uint8_t>(value)) item.shootRange = *v;
            else warnBadNum(key, value);
        } else if (key == "floorchange") {
            std::transform(value.begin(), value.end(), value.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            item.floor_change = true;
            if (value == "down") item.floor_change_down = true;
            else if (value == "north") item.floor_change_north = true;
            else if (value == "south") item.floor_change_south = true;
            else if (value == "east") item.floor_change_east = true;
            else if (value == "west") item.floor_change_west = true;
            else if (value == "northex" || value == "northalt") item.floor_change_north_ex = true;
            else if (value == "southex" || value == "southalt") item.floor_change_south_ex = true;
            else if (value == "eastex" || value == "eastalt") item.floor_change_east_ex = true;
            else if (value == "westex" || value == "westalt") item.floor_change_west_ex = true;
        } else if (key == "slottype") {
            std::transform(value.begin(), value.end(), value.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (value == "head") item.slot_position = Domain::SlotPosition::Head;
            else if (value == "necklace") item.slot_position = Domain::SlotPosition::Necklace;
            else if (value == "backpack") item.slot_position = Domain::SlotPosition::Backpack;
            else if (value == "body" || value == "armor") item.slot_position = Domain::SlotPosition::Armor;
            else if (value == "hand") item.slot_position = Domain::SlotPosition::Hand;
            else if (value == "right-hand") item.slot_position = Domain::SlotPosition::Right;
            else if (value == "left-hand") item.slot_position = Domain::SlotPosition::Left;
            else if (value == "legs") item.slot_position = Domain::SlotPosition::Legs;
            else if (value == "feet") item.slot_position = Domain::SlotPosition::Feet;
            else if (value == "ring") item.slot_position = Domain::SlotPosition::Ring;
            else if (value == "ammo") item.slot_position = Domain::SlotPosition::Ammo;
            else if (value == "two-handed") item.slot_position = Domain::SlotPosition::TwoHand;
        } else if (key == "weapontype") {
            std::transform(value.begin(), value.end(), value.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (value == "sword") item.weapon_type = Domain::WeaponType::Sword;
            else if (value == "club") item.weapon_type = Domain::WeaponType::Club;
            else if (value == "axe") item.weapon_type = Domain::WeaponType::Axe;
            else if (value == "shield") item.weapon_type = Domain::WeaponType::Shield;
            else if (value == "distance") item.weapon_type = Domain::WeaponType::Distance;
            else if (value == "wand") item.weapon_type = Domain::WeaponType::Wand;
            else if (value == "ammunition") item.weapon_type = Domain::WeaponType::Ammo;
        } else if (key == "ammotype") {
            item.ammoType = value;
        } else if (key == "containersize") {
            if (const auto v = parseIntSafe<uint16_t>(value)) item.volume = *v;
            else warnBadNum(key, value);
        } else if (key == "rotateto") {
            if (const auto v = parseIntSafe<uint16_t>(value)) item.rotateTo = *v;
            else warnBadNum(key, value);
        } else if (key == "readable") {
            item.can_read_text = parseBoolStr(value);
        } else if (key == "writeable") {
            item.can_write_text = parseBoolStr(value);
        } else if (key == "maxtextlen" || key == "maxtextlength") {
            if (const auto v = parseIntSafe<uint16_t>(value)) item.maxTextLen = *v;
            else warnBadNum(key, value);
        } else if (key == "allowdistread") {
            item.allow_dist_read = parseBoolStr(value);
        } else if (key == "lightlevel") {
            if (const auto v = parseIntSafe<uint8_t>(value)) item.light_level = *v;
            else warnBadNum(key, value);
        } else if (key == "lightcolor") {
            if (const auto v = parseIntSafe<uint8_t>(value)) item.light_color = *v;
            else warnBadNum(key, value);
        } else if (key == "speed") {
            if (const auto v = parseIntSafe<uint16_t>(value)) item.speed = *v;
            else warnBadNum(key, value);
        } else if (key == "charges") {
            if (const auto v = parseIntSafe<uint32_t>(value)) item.charges = *v;
            else warnBadNum(key, value);
        } else if (key == "showcharges") {
            item.extra_chargeable = parseBoolStr(value);
        } else if (key == "decayto") {
            if (const auto parsed = parseIntSafe<int32_t>(value)) {
                if (*parsed < 0) item.decayTo = -1;
                else if (*parsed <= 65535) item.decayTo = *parsed;
            } else warnBadNum(key, value);
        } else if (key == "duration" || key == "decaytime") {
            if (const auto parsed = parseIntSafe<uint32_t>(value)) {
                if (key == "duration" || !item.decayDuration.has_value()) {
                    item.decayDuration = *parsed;
                }
            } else warnBadNum(key, value);
        } else if (key == "stopduration") {
            item.stopDuration = parseBoolStr(value);
        } else if (key == "minimapcolor") {
            if (const auto v = parseIntSafe<uint16_t>(value)) item.minimap_color = *v;
            else warnBadNum(key, value);
        } else if (key == "pickupable") {
            item.is_pickupable = parseBoolStr(value);
        } else if (key == "unpassable" || key == "blocking") {
            item.is_unpassable = parseBoolStr(value);
        } else if (key == "blockprojectile") {
            item.blocks_projectile = parseBoolStr(value);
        } else if (key == "walkstack") {
            item.is_walkstack = parseBoolStr(value);
        } else if (key == "alwaysontop") {
            item.is_alwaysontop = parseBoolStr(value);
        } else if (key == "toporder") {
            if (const auto v = parseIntSafe<uint8_t>(value); v && *v <= 3u) {
                item.top_order = static_cast<int8_t>(*v);
            } else {
                warnBadNum(key, value);
            }
        } else if (key == "forceuse") {
            item.force_use = parseBoolStr(value);
        } else if (key == "multiuse" || key == "usable" || key == "useable") {
            item.useable = parseBoolStr(value);
        } else if (key == "fulltile" || key == "fullground") {
            item.full_tile = parseBoolStr(value);
        }
    }
}

} // namespace MapEditor::IO
