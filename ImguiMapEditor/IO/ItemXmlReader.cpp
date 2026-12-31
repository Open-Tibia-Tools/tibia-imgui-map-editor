#include "ItemXmlReader.h"
#include "IO/MaterialIncludeResolver.h"
#include "IO/XmlUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <charconv>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <spdlog/spdlog.h>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace MapEditor::IO {

std::vector<std::filesystem::path>
ItemXmlReader::collectCandidatePaths(const std::filesystem::path& base_dir) {
    if (base_dir.empty()) {
        return {};
    }
    if (auto manifest_items = collectManifestSectionPaths(base_dir, "items");
        manifest_items.has_value()) {
        return *manifest_items;
    }

    std::vector<std::filesystem::path> out;
    std::unordered_set<std::string> seen;
    auto tryAdd = [&](const std::filesystem::path& cand) {
        std::error_code ec;
        if (cand.empty() || !std::filesystem::is_regular_file(cand, ec) || ec) {
            return;
        }
        if (XmlUtils::peekRootElement(cand).root_name_lower != "items") {
            return;
        }
        const std::string key = Utils::pathComparisonKey(cand);
        if (seen.insert(key).second) {
            out.push_back(cand);
        }
    };

    tryAdd(base_dir / "items.xml");
    for (const auto& xml_file :
         XmlUtils::collectXmlFiles(base_dir / "items", false)) {
        tryAdd(xml_file);
    }
    return out;
}

namespace {

template <typename T>
std::optional<T> parseBoundedInt(std::string_view raw, int64_t minVal,
                                 int64_t maxVal) noexcept {
    const auto parsed = parseInteger<int64_t>(raw);
    if (!parsed || *parsed < minVal || *parsed > maxVal) {
        return std::nullopt;
    }
    return static_cast<T>(*parsed);
}

std::optional<float> parseFloatSafe(std::string_view raw) noexcept {
    const auto text = Utils::trimAsciiWhitespace(raw);
    if (text.empty()) {
        return std::nullopt;
    }
    float value = 0.0f;
    const auto [ptr, ec] =
        std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size() ||
        !std::isfinite(value)) {
        return std::nullopt;
    }
    return value;
}

bool parseBoolStr(std::string_view value) noexcept {
    const auto trimmed = Utils::trimAsciiWhitespace(value);
    if (trimmed.empty()) {
        return false;
    }
    const unsigned char first = static_cast<unsigned char>(trimmed.front());
    const char lower = (first >= 'A' && first <= 'Z')
                           ? static_cast<char>(first + ('a' - 'A'))
                           : static_cast<char>(first);
    return lower != '0' && lower != 'f' && lower != 'n';
}

std::optional<uint16_t> parseIdAttrU16(const pugi::xml_node& node,
                                       const pugi::xml_attribute& attr,
                                       const char* attrName,
                                       std::vector<std::string>& warnings) {
    const std::string_view raw = attr.value();
    const auto parsed = parseBoundedInt<uint16_t>(raw, 0, 65535);
    if (!parsed) {
        warnings.push_back(std::format(
            "Invalid or out-of-range {}='{}' at offset {} (valid 0..65535)",
            attrName, raw, node.offset_debug()));
    }
    return parsed;
}

struct PairedClientRange {
    std::optional<uint32_t> start;
    std::optional<uint32_t> end;
};

PairedClientRange parsePairedClientRange(const pugi::xml_node& itemNode,
                                         uint32_t fromId,
                                         uint32_t toId,
                                         std::vector<std::string>& warnings) {
    PairedClientRange range;
    const auto fromClientAttr = itemNode.attribute("fromclientid");
    if (!fromClientAttr) {
        return range;
    }

    const auto parsedFromCid =
        parseIdAttrU16(itemNode, fromClientAttr, "fromclientid", warnings);
    if (!parsedFromCid) {
        return range;
    }

    uint32_t fromCid = *parsedFromCid;
    if (const auto toClientAttr = itemNode.attribute("toclientid")) {
        const auto parsedToCid =
            parseIdAttrU16(itemNode, toClientAttr, "toclientid", warnings);
        if (!parsedToCid) {
            return range;
        }
        uint32_t toCid = *parsedToCid;
        if (fromCid > toCid) {
            warnings.push_back(std::format(
                "Inverted paired fromclientid/toclientid range ({} > {}), swapping",
                fromCid, toCid));
            std::swap(fromCid, toCid);
        }
        range.end = toCid;

        const uint32_t serverSpan = toId - fromId;
        const uint32_t clientSpan = toCid - fromCid;
        if (serverSpan > clientSpan) {
            warnings.push_back(std::format(
                "Mismatched paired fromid/toid ({}..{}) and fromclientid/toclientid ({}..{}) span lengths; omitting client_id for tail server IDs beyond toclientid",
                fromId, toId, fromCid, toCid));
        } else if (serverSpan < clientSpan) {
            warnings.push_back(std::format(
                "Mismatched paired fromid/toid ({}..{}) and fromclientid/toclientid ({}..{}) span lengths; trailing client IDs beyond fromid..toid span are unused",
                fromId, toId, fromCid, toCid));
        }
    }

    range.start = fromCid;
    return range;
}

std::optional<Domain::ItemTypeEnum> parseItemTypeEnum(std::string_view raw) {
    const std::string value = Utils::toLowerAscii(raw);
    if (value == "depot") return Domain::ItemTypeEnum::Depot;
    if (value == "mailbox") return Domain::ItemTypeEnum::Mailbox;
    if (value == "trashholder") return Domain::ItemTypeEnum::TrashHolder;
    if (value == "container") return Domain::ItemTypeEnum::Container;
    if (value == "door") return Domain::ItemTypeEnum::Door;
    if (value == "magicfield") return Domain::ItemTypeEnum::MagicField;
    if (value == "teleport") return Domain::ItemTypeEnum::Teleport;
    if (value == "bed") return Domain::ItemTypeEnum::Bed;
    if (value == "key") return Domain::ItemTypeEnum::Key;
    if (value == "podium") return Domain::ItemTypeEnum::Podium;
    if (value == "rune") return Domain::ItemTypeEnum::Rune;
    return std::nullopt;
}

std::optional<XmlSpecialItemType> parseSpecialItemType(std::string_view value) {
    if (value == "rewardchest") return XmlSpecialItemType::RewardChest;
    if (value == "carpet") return XmlSpecialItemType::Carpet;
    if (value == "ladder") return XmlSpecialItemType::Ladder;
    if (value == "dummy") return XmlSpecialItemType::Dummy;
    if (value == "magicshieldpotion") return XmlSpecialItemType::MagicShieldPotion;
    return std::nullopt;
}

void applyFloorChange(std::string_view raw, XmlItemFragment& item) {
    const std::string value = Utils::toLowerAscii(raw);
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
}

std::optional<Domain::SlotPosition> parseSlotPosition(std::string_view raw) {
    const std::string value = Utils::toLowerAscii(raw);
    if (value == "head") return Domain::SlotPosition::Head;
    if (value == "necklace") return Domain::SlotPosition::Necklace;
    if (value == "backpack") return Domain::SlotPosition::Backpack;
    if (value == "body" || value == "armor") return Domain::SlotPosition::Armor;
    if (value == "hand") return Domain::SlotPosition::Hand;
    if (value == "right-hand") return Domain::SlotPosition::Right;
    if (value == "left-hand") return Domain::SlotPosition::Left;
    if (value == "legs") return Domain::SlotPosition::Legs;
    if (value == "feet") return Domain::SlotPosition::Feet;
    if (value == "ring") return Domain::SlotPosition::Ring;
    if (value == "ammo") return Domain::SlotPosition::Ammo;
    if (value == "two-handed" || value == "dualwielding") return Domain::SlotPosition::TwoHand;
    return std::nullopt;
}

std::optional<Domain::WeaponType> parseWeaponType(std::string_view raw) {
    const std::string value = Utils::toLowerAscii(raw);
    if (value == "fist") return Domain::WeaponType::Fist;
    if (value == "sword") return Domain::WeaponType::Sword;
    if (value == "club") return Domain::WeaponType::Club;
    if (value == "axe") return Domain::WeaponType::Axe;
    if (value == "shield" || value == "spellbook") return Domain::WeaponType::Shield;
    if (value == "distance" || value == "missile") return Domain::WeaponType::Distance;
    if (value == "wand") return Domain::WeaponType::Wand;
    if (value == "ammunition") return Domain::WeaponType::Ammo;
    return std::nullopt;
}

bool applyBooleanAttribute(std::string_view key,
                           std::string_view rawValue,
                           XmlItemFragment& item) {
    if (key == "readable") {
        item.can_read_text = parseBoolStr(rawValue);
    } else if (key == "writeable") {
        item.can_write_text = parseBoolStr(rawValue);
    } else if (key == "allowdistread") {
        item.allow_dist_read = parseBoolStr(rawValue);
    } else if (key == "showcharges") {
        item.extra_chargeable = parseBoolStr(rawValue);
    } else if (key == "stopduration") {
        item.stopDuration = parseBoolStr(rawValue);
    } else if (key == "movable" || key == "moveable") {
        item.is_moveable = parseBoolStr(rawValue);
    } else if (key == "pickupable") {
        item.is_pickupable = parseBoolStr(rawValue);
    } else if (key == "allowpickupable") {
        item.allow_pickupable = parseBoolStr(rawValue);
    } else if (key == "unpassable" || key == "blocking") {
        item.is_unpassable = parseBoolStr(rawValue);
    } else if (key == "blockprojectile") {
        item.blocks_projectile = parseBoolStr(rawValue);
    } else if (key == "blockpathfind") {
        item.blocks_pathfinder = parseBoolStr(rawValue);
    } else if (key == "walkstack") {
        item.is_walkstack = parseBoolStr(rawValue);
    } else if (key == "alwaysontop") {
        item.is_alwaysontop = parseBoolStr(rawValue);
    } else if (key == "forceuse") {
        item.force_use = parseBoolStr(rawValue);
    } else if (key == "multiuse" || key == "usable" || key == "useable") {
        item.useable = parseBoolStr(rawValue);
    } else if (key == "fulltile" || key == "fullground") {
        item.full_tile = parseBoolStr(rawValue);
    } else if (key == "wrapcontainer") {
        item.is_wrappable = parseBoolStr(rawValue);
    } else if (key == "fluidcontainer") {
        if (parseBoolStr(rawValue)) {
            item.group = Domain::ItemGroup::Fluid;
        }
    } else {
        return false;
    }
    return true;
}

bool applyEnumOrTextAttribute(std::string_view key,
                              const std::string& rawValue,
                              XmlItemFragment& item) {
    if (key == "type") {
        const std::string lowered = Utils::toLowerAscii(rawValue);
        if (const auto parsed = parseItemTypeEnum(lowered)) {
            item.item_type = *parsed;
            if (*parsed == Domain::ItemTypeEnum::Container) {
                item.group = Domain::ItemGroup::Container;
            }
        } else if (const auto special = parseSpecialItemType(lowered)) {
            item.special_item_type = *special;
            if (*special == XmlSpecialItemType::RewardChest) {
                item.group = Domain::ItemGroup::Container;
            }
        }
    } else if (key == "description") {
        item.description = rawValue;
    } else if (key == "floorchange") {
        applyFloorChange(rawValue, item);
    } else if (key == "field") {
        item.group = Domain::ItemGroup::MagicField;
        item.item_type = Domain::ItemTypeEnum::MagicField;
    } else if (key == "fluidsource") {
        const auto trimmed = Utils::trimAsciiWhitespace(rawValue);
        if (!trimmed.empty()) {
            item.fluid_source = Utils::toLowerAscii(trimmed);
        }
    } else if (key == "slottype") {
        if (const auto parsed = parseSlotPosition(rawValue)) {
            item.slot_position =
                item.slot_position.value_or(Domain::SlotPosition::None) | *parsed;
        }
        if (Utils::equalsIgnoreCaseAscii(Utils::trimAsciiWhitespace(rawValue), "dualwielding")) {
            item.is_dual_wielding = true;
        }
    } else if (key == "weapontype") {
        if (const auto parsed = parseWeaponType(rawValue)) {
            item.weapon_type = *parsed;
        }
    } else if (key == "ammotype") {
        item.ammoType = rawValue;
    } else if (key == "corpsetype") {
        const auto trimmed = Utils::trimAsciiWhitespace(rawValue);
        if (!trimmed.empty() && !Utils::equalsIgnoreCaseAscii(trimmed, "none")) {
            item.is_corpse = true;
        }
    } else {
        return false;
    }
    return true;
}

void applyNumericAttribute(std::string_view key,
                           std::string_view rawValue,
                           XmlItemFragment& item,
                           std::vector<std::string>& warnings) {
    auto warnBadNum = [&]() {
        if (!Utils::trimAsciiWhitespace(rawValue).empty()) {
            warnings.push_back(std::format(
                "Item {}: invalid numeric attribute '{}'='{}'",
                item.server_id, key, rawValue));
        }
    };
    constexpr int64_t kU8Max = std::numeric_limits<uint8_t>::max();
    constexpr int64_t kU16Max = std::numeric_limits<uint16_t>::max();
    constexpr int64_t kU32Max = std::numeric_limits<uint32_t>::max();
    constexpr int64_t kI16Min = std::numeric_limits<int16_t>::min();
    constexpr int64_t kI16Max = std::numeric_limits<int16_t>::max();
    constexpr int64_t kI32Min = std::numeric_limits<int32_t>::min();
    constexpr int64_t kI32Max = std::numeric_limits<int32_t>::max();

    if (key == "clientid" || key == "client_id") {
        if (const auto v = parseBoundedInt<uint32_t>(rawValue, 0, kU32Max)) item.client_id = *v;
        else warnBadNum();
    } else if (key == "weight") {
        if (const auto v = parseFloatSafe(rawValue)) item.weight = *v / 100.0f;
        else warnBadNum();
    } else if (key == "armor") {
        if (const auto v = parseBoundedInt<int16_t>(rawValue, kI16Min, kI16Max)) item.armor = *v;
        else warnBadNum();
    } else if (key == "defense") {
        if (const auto v = parseBoundedInt<int16_t>(rawValue, kI16Min, kI16Max)) item.defense = *v;
        else warnBadNum();
    } else if (key == "attack") {
        if (const auto v = parseBoundedInt<int16_t>(rawValue, kI16Min, kI16Max)) item.attack = *v;
        else warnBadNum();
    } else if (key == "range" || key == "shootrange") {
        if (const auto v = parseBoundedInt<uint8_t>(rawValue, 0, kU8Max)) item.shootRange = *v;
        else warnBadNum();
    } else if (key == "containersize") {
        if (const auto v = parseBoundedInt<uint16_t>(rawValue, 0, kU16Max)) item.volume = *v;
        else warnBadNum();
    } else if (key == "rotateto") {
        if (const auto v = parseBoundedInt<uint16_t>(rawValue, 0, kU16Max)) item.rotateTo = *v;
        else warnBadNum();
    } else if (key == "maxtextlen" || key == "maxtextlength") {
        if (const auto v = parseBoundedInt<uint16_t>(rawValue, 0, kU16Max)) item.maxTextLen = *v;
        else warnBadNum();
    } else if (key == "writeonceitemid") {
        if (const auto v = parseBoundedInt<uint16_t>(rawValue, 0, kU16Max)) item.write_once_item_id = *v;
        else warnBadNum();
    } else if (key == "lightlevel") {
        if (const auto v = parseBoundedInt<uint8_t>(rawValue, 0, kU8Max)) item.light_level = *v;
        else warnBadNum();
    } else if (key == "lightcolor") {
        if (const auto v = parseBoundedInt<uint8_t>(rawValue, 0, kU8Max)) item.light_color = *v;
        else warnBadNum();
    } else if (key == "speed") {
        if (const auto v = parseBoundedInt<int32_t>(rawValue, kI32Min, kI32Max)) item.speed_bonus = *v;
        else warnBadNum();
    } else if (key == "transformdeequipto") {
        if (const auto v = parseBoundedInt<uint16_t>(rawValue, 0, kU16Max)) item.transform_de_equip_to = *v;
        else warnBadNum();
    } else if (key == "wrapableto") {
        if (const auto v = parseBoundedInt<uint16_t>(rawValue, 0, kU16Max)) item.wrapable_to = *v;
        else warnBadNum();
    } else if (key == "unwrapableto") {
        if (const auto v = parseBoundedInt<uint16_t>(rawValue, 0, kU16Max)) item.unwrapable_to = *v;
        else warnBadNum();
    } else if (key == "charges") {
        if (const auto v = parseBoundedInt<uint32_t>(rawValue, 0, kU32Max)) item.charges = *v;
        else warnBadNum();
    } else if (key == "classification") {
        if (const auto v = parseBoundedInt<uint8_t>(rawValue, 0, kU8Max)) item.classification = *v;
        else warnBadNum();
    } else if (key == "decayto") {
        if (const auto parsed = parseInteger<int64_t>(rawValue)) {
            if (*parsed < 0) item.decayTo = -1;
            else if (*parsed <= kU16Max) item.decayTo = static_cast<int32_t>(*parsed);
            else warnBadNum();
        } else {
            warnBadNum();
        }
    } else if (key == "duration" || key == "decaytime") {
        if (const auto parsed = parseBoundedInt<uint32_t>(rawValue, 0, kU32Max)) {
            if (key == "duration" || !item.decayDuration.has_value()) {
                item.decayDuration = *parsed;
            }
        } else {
            warnBadNum();
        }
    } else if (key == "minimapcolor") {
        if (const auto v = parseBoundedInt<uint16_t>(rawValue, 0, kU16Max)) item.minimap_color = *v;
        else warnBadNum();
    } else if (key == "toporder") {
        if (const auto v = parseBoundedInt<int8_t>(rawValue, 0, 3)) item.top_order = *v;
        else warnBadNum();
    }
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
            if (const auto id = parseIdAttrU16(itemNode, attr, "id", result.warnings)) {
                if (*id >= 1u && *id < 100u) {
                    if (const auto nameAttr = itemNode.attribute("name")) {
                        const auto trimmedName = Utils::trimAsciiWhitespace(nameAttr.value());
                        if (!trimmedName.empty()) {
                            result.fluid_entries.push_back(XmlFluidEntry{
                                .id = *id,
                                .name = std::string(trimmedName),
                            });
                        }
                    }
                } else {
                    parseItemNode(itemNode, *id, result.items, result.warnings);
                    result.items_loaded++;
                }
            }
        } else if (itemNode.attribute("fromid")) {
            parseServerIdRangeNode(itemNode, result);
        } else if (itemNode.attribute("fromclientid")) {
            parseClientIdRangeNode(itemNode, result);
        } else {
            result.warnings.push_back(std::format(
                "Item node missing id, fromid, or fromclientid at offset {}",
                itemNode.offset_debug()));
        }
    }

    result.success = true;
    spdlog::info("[ItemXmlReader] Loaded {} override fragments from XML", result.items_loaded);
    return result;
}

void ItemXmlReader::parseServerIdRangeNode(const pugi::xml_node& itemNode,
                                           ItemXmlResult& result) {
    const auto fromAttr = itemNode.attribute("fromid");
    const auto toAttr = itemNode.attribute("toid");
    if (!toAttr) {
        result.warnings.push_back(std::format(
            "Item node with fromid missing toid at offset {}",
            itemNode.offset_debug()));
        return;
    }

    const auto parsedFrom = parseIdAttrU16(itemNode, fromAttr, "fromid", result.warnings);
    const auto parsedTo = parseIdAttrU16(itemNode, toAttr, "toid", result.warnings);
    if (!parsedFrom || !parsedTo) {
        return;
    }

    const uint32_t fromId = *parsedFrom;
    const uint32_t toId = *parsedTo;
    if (fromId > toId) {
        result.warnings.push_back(std::format(
            "Inverted fromid/toid range ({} > {}), ignoring", fromId, toId));
        return;
    }

    const PairedClientRange paired =
        parsePairedClientRange(itemNode, fromId, toId, result.warnings);

    for (uint32_t currentId = fromId; currentId <= toId; ++currentId) {
        const size_t prevSize = result.items.size();
        parseItemNode(itemNode, static_cast<uint16_t>(currentId),
                      result.items, result.warnings);
        if (paired.start.has_value() && result.items.size() > prevSize) {
            const uint32_t mappedCid = *paired.start + (currentId - fromId);
            if (mappedCid <= 65535u &&
                (!paired.end.has_value() || mappedCid <= *paired.end)) {
                result.items.back().client_id = mappedCid;
            }
        }
        result.items_loaded++;
    }
}

void ItemXmlReader::parseClientIdRangeNode(const pugi::xml_node& itemNode,
                                           ItemXmlResult& result) {
    const auto fromClientAttr = itemNode.attribute("fromclientid");
    const auto toClientAttr = itemNode.attribute("toclientid");
    if (!toClientAttr) {
        result.warnings.push_back(std::format(
            "Item node with fromclientid missing toclientid at offset {}",
            itemNode.offset_debug()));
        return;
    }

    const auto parsedFromCid =
        parseIdAttrU16(itemNode, fromClientAttr, "fromclientid", result.warnings);
    const auto parsedToCid =
        parseIdAttrU16(itemNode, toClientAttr, "toclientid", result.warnings);
    if (!parsedFromCid || !parsedToCid) {
        return;
    }

    const uint32_t fromCid = *parsedFromCid;
    const uint32_t toCid = *parsedToCid;
    if (fromCid > toCid) {
        result.warnings.push_back(std::format(
            "Inverted fromclientid/toclientid range ({} > {}), ignoring",
            fromCid, toCid));
        return;
    }

    for (uint32_t currentCid = fromCid; currentCid <= toCid; ++currentCid) {
        const size_t prevSize = result.items.size();
        parseItemNode(itemNode, 0, result.items, result.warnings);
        if (result.items.size() > prevSize) {
            result.items.back().client_id = currentCid;
        }
        result.items_loaded++;
    }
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
    pugi::xml_attribute clientIdAttr = itemNode.attribute("clientid");
    if (!clientIdAttr) clientIdAttr = itemNode.attribute("client_id");
    if (!clientIdAttr) clientIdAttr = itemNode.attribute("clientId");
    if (clientIdAttr) {
        if (const auto cid = parseBoundedInt<uint32_t>(
                clientIdAttr.value(), 0, 65535)) {
            item.client_id = *cid;
        } else {
            warnings.push_back(std::format(
                "Item {}: invalid {}='{}' (valid 0..65535)",
                id, clientIdAttr.name(), clientIdAttr.value()));
        }
    }

    parseAttributes(itemNode, item, warnings);
    items.push_back(std::move(item));
}

void ItemXmlReader::parseAttributes(
    const pugi::xml_node& itemNode,
    XmlItemFragment& item,
    std::vector<std::string>& warnings) {
    for (pugi::xml_node attrNode : itemNode.children("attribute")) {
        const pugi::xml_attribute keyAttr = attrNode.attribute("key");
        const pugi::xml_attribute valAttr = attrNode.attribute("value");
        if (!keyAttr || !valAttr) {
            continue;
        }

        const std::string key = Utils::toLowerAscii(keyAttr.as_string());
        const std::string rawValue = valAttr.as_string();
        if (applyBooleanAttribute(key, rawValue, item)) {
            continue;
        }
        if (applyEnumOrTextAttribute(key, rawValue, item)) {
            continue;
        }
        applyNumericAttribute(key, rawValue, item, warnings);
    }
}

} // namespace MapEditor::IO
