#include "OtbReader.h"
#include "NodeFileReader.h"
#include "Utils/PathUtf8.h"
#include <array>
#include <cstring>
#include <exception>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace IO {
namespace {

Domain::ItemGroup mapGroup(uint8_t group) {
    switch (group) {
        case 0: return Domain::ItemGroup::None;
        case 1: return Domain::ItemGroup::Ground;
        case 2: return Domain::ItemGroup::Container;
        case 3: return Domain::ItemGroup::Weapon;
        case 4: return Domain::ItemGroup::Ammunition;
        case 5: return Domain::ItemGroup::Armor;
        case 6: return Domain::ItemGroup::Charges;
        case 7: return Domain::ItemGroup::Teleport;
        case 8: return Domain::ItemGroup::MagicField;
        case 9: return Domain::ItemGroup::Writeable;
        case 10: return Domain::ItemGroup::Key;
        case 11: return Domain::ItemGroup::Splash;
        case 12: return Domain::ItemGroup::Fluid;
        case 13: return Domain::ItemGroup::Door;
        case 14: return Domain::ItemGroup::Deprecated;
        case 15: return Domain::ItemGroup::Podium;
        default: return Domain::ItemGroup::None;
    }
}

Domain::ItemFlag parseFlags(uint32_t flags) {
    Domain::ItemFlag result = Domain::ItemFlag::None;

    if (flags & OtbFlags::Unpassable) result = result | Domain::ItemFlag::Unpassable;
    if (flags & OtbFlags::BlockMissiles) result = result | Domain::ItemFlag::BlockMissiles;
    if (flags & OtbFlags::BlockPathfinder) result = result | Domain::ItemFlag::BlockPathfinder;
    if (flags & OtbFlags::HasElevation) result = result | Domain::ItemFlag::HasElevation;
    if (flags & OtbFlags::MultiUse) result = result | Domain::ItemFlag::Useable;
    if (flags & OtbFlags::Pickupable) result = result | Domain::ItemFlag::Pickupable;
    if (flags & OtbFlags::Movable) result = result | Domain::ItemFlag::Moveable;
    if (flags & OtbFlags::Stackable) result = result | Domain::ItemFlag::Stackable;
    if (flags & OtbFlags::FloorChangeDown) result = result | Domain::ItemFlag::FloorChangeDown;
    if (flags & OtbFlags::FloorChangeNorth) result = result | Domain::ItemFlag::FloorChangeNorth;
    if (flags & OtbFlags::FloorChangeEast) result = result | Domain::ItemFlag::FloorChangeEast;
    if (flags & OtbFlags::FloorChangeSouth) result = result | Domain::ItemFlag::FloorChangeSouth;
    if (flags & OtbFlags::FloorChangeWest) result = result | Domain::ItemFlag::FloorChangeWest;
    if (flags & OtbFlags::StackOrder) result = result | Domain::ItemFlag::AlwaysOnBottom;
    if (flags & OtbFlags::Readable) result = result | Domain::ItemFlag::CanReadText;
    if (flags & OtbFlags::Rotatable) result = result | Domain::ItemFlag::Rotatable;
    if (flags & OtbFlags::Hangable) result = result | Domain::ItemFlag::IsHangable;
    if (flags & OtbFlags::HookEast) result = result | Domain::ItemFlag::HookEast;
    if (flags & OtbFlags::HookSouth) result = result | Domain::ItemFlag::HookSouth;
    if (flags & OtbFlags::CanNotDecay) result = result | Domain::ItemFlag::CanNotDecay;
    if (flags & OtbFlags::AllowDistanceRead) result = result | Domain::ItemFlag::AllowDistRead;
    if (flags & OtbFlags::ClientCharges) result = result | Domain::ItemFlag::ClientCharges;
    if (flags & OtbFlags::IgnoreLook) result = result | Domain::ItemFlag::IgnoreLook;
    if (flags & OtbFlags::IsAnimation) result = result | Domain::ItemFlag::Animation;
    if (flags & OtbFlags::FullGround) result = result | Domain::ItemFlag::FullTile;
    if (flags & OtbFlags::ForceUse) result = result | Domain::ItemFlag::ForceUse;

    return result;
}

bool parseRootVersion(BinaryNode* root, OtbVersionInfo& out) {
    if (!root->skip(1)) {
        return false;
    }
    uint32_t unused_flags = 0;
    if (!root->getU32(unused_flags)) {
        return false;
    }

    uint8_t attr = 0;
    if (!root->getU8(attr) || attr != 0x01) {
        return false;
    }

    uint16_t data_len = 0;
    if (!root->getU16(data_len) || data_len < 12) {
        return false;
    }

    if (!root->getU32(out.major_version) ||
        !root->getU32(out.minor_version) ||
        !root->getU32(out.build_number)) {
        return false;
    }

    size_t consumed = 12;
    if (data_len >= 140) {
        std::array<uint8_t, 128> csd_buf{};
        if (!root->getRAW(csd_buf.data(), csd_buf.size())) {
            return false;
        }
        size_t csd_len = 0;
        while (csd_len < csd_buf.size() && csd_buf[csd_len] != 0) {
            ++csd_len;
        }
        out.csd_version.assign(reinterpret_cast<const char*>(csd_buf.data()), csd_len);
        consumed += 128;
    }

    if (data_len > consumed) {
        root->skip(data_len - consumed);
    }

    out.valid = true;
    return true;
}

} // namespace

OtbResult OtbReader::read(const std::filesystem::path& path) {
    OtbResult result;

    DiskNodeFileReadHandle file(path, {"OTBI", std::string(4, '\0')});
    if (!file.isOk()) {
        result.error = "Failed to open file: " + file.getErrorMessage();
        return result;
    }

    BinaryNode* root = file.getRootNode();
    if (!root) {
        result.error = "Failed to read root node";
        return result;
    }

    if (!parseRootVersion(root, result.version)) {
        result.error = "Invalid OTB root version header";
        return result;
    }

    size_t item_count = 0;
    for (BinaryNode* node = root->getChild(); node != nullptr; node = node->advance()) {
        try {
            ServerItemFragment item;

            uint8_t group = 0;
            if (!node->getU8(group)) continue;
            item.group = mapGroup(group);

            uint32_t flags = 0;
            if (!node->getU32(flags)) continue;
            item.otb_flags = flags;
            item.flags = parseFlags(flags);

            bool has_writeable3 = false;
            std::optional<uint16_t> max_read_write_chars;
            std::optional<uint16_t> max_read_chars;

            uint8_t attr_type = 0;
            while (node->getU8(attr_type)) {
                uint16_t len = 0;
                if (!node->getU16(len)) break;
                if (len > node->bytesRemaining()) {
                    spdlog::warn("OTB item attribute 0x{:02X} length {} exceeds node remaining {}",
                                 attr_type, len, node->bytesRemaining());
                    break;
                }

                const size_t before = node->bytesRemaining();

                switch (static_cast<OtbAttribute>(attr_type)) {
                    case OtbAttribute::ServerId: {
                        if (len == 2) {
                            uint16_t sid = 0;
                            if (node->getU16(sid)) item.server_id = sid;
                        } else if (len == 4) {
                            uint32_t sid32 = 0;
                            if (node->getU32(sid32)) item.server_id = sid32;
                        }
                        break;
                    }
                    case OtbAttribute::ClientId: {
                        if (len == 2) {
                            uint16_t cid = 0;
                            if (node->getU16(cid)) item.client_id = cid;
                        } else if (len == 4) {
                            uint32_t cid32 = 0;
                            if (node->getU32(cid32)) item.client_id = cid32;
                        }
                        break;
                    }
                    case OtbAttribute::Name: {
                        if (len > 0) {
                            node->getRAW(item.name, len);
                        } else {
                            item.name.clear();
                        }
                        break;
                    }
                    case OtbAttribute::Description: {
                        if (len > 0) {
                            node->getRAW(item.description, len);
                        } else {
                            item.description.clear();
                        }
                        break;
                    }
                    case OtbAttribute::Speed: {
                        uint16_t speed = 0;
                        if (len == 2 && node->getU16(speed)) {
                            item.speed = speed;
                        }
                        break;
                    }
                    case OtbAttribute::MaxItems: {
                        uint16_t vol = 0;
                        if (len == 2 && node->getU16(vol)) {
                            item.volume = vol;
                        }
                        break;
                    }
                    case OtbAttribute::Weight: {
                        double weight = 0.0;
                        if (len == sizeof(double) &&
                            node->getRAW(reinterpret_cast<uint8_t*>(&weight), sizeof(double))) {
                            item.weight = static_cast<float>(weight);
                        }
                        break;
                    }
                    case OtbAttribute::RotateTo: {
                        uint16_t rot = 0;
                        if (len == 2 && node->getU16(rot)) {
                            item.rotateTo = rot;
                        }
                        break;
                    }
                    case OtbAttribute::Decay:
                    case OtbAttribute::Decay2: {
                        item.flags = item.flags | Domain::ItemFlag::Decays;
                        break;
                    }
                    case OtbAttribute::SpriteHash: {
                        std::array<uint8_t, 16> hash{};
                        if (len == 16 && node->getRAW(hash.data(), hash.size())) {
                            item.sprite_hash = hash;
                        }
                        break;
                    }
                    case OtbAttribute::MinimapColor: {
                        uint16_t color = 0;
                        if (len == 2 && node->getU16(color)) {
                            item.minimap_color = color;
                        }
                        break;
                    }
                    case OtbAttribute::MaxReadWriteChars: {
                        uint16_t max_len = 0;
                        if (len == 2 && node->getU16(max_len)) {
                            max_read_write_chars = max_len;
                        }
                        break;
                    }
                    case OtbAttribute::MaxReadChars: {
                        uint16_t max_len = 0;
                        if (len == 2 && node->getU16(max_len)) {
                            max_read_chars = max_len;
                        }
                        break;
                    }
                    case OtbAttribute::Light: {
                        uint16_t level = 0;
                        uint16_t color = 0;
                        if (len == 4 && node->getU16(level) && node->getU16(color)) {
                            item.light_level = static_cast<uint8_t>(level);
                            item.light_color = static_cast<uint8_t>(color);
                        }
                        break;
                    }
                    case OtbAttribute::Light2: {
                        if (len == 8) {
                            uint32_t level = 0;
                            uint32_t color = 0;
                            if (node->getU32(level) && node->getU32(color)) {
                                item.light_level = static_cast<uint8_t>(level);
                                item.light_color = static_cast<uint8_t>(color);
                            }
                        } else if (len == 4) {
                            uint16_t level = 0;
                            uint16_t color = 0;
                            if (node->getU16(level) && node->getU16(color)) {
                                item.light_level = static_cast<uint8_t>(level);
                                item.light_color = static_cast<uint8_t>(color);
                            }
                        }
                        break;
                    }
                    case OtbAttribute::StackOrder: {
                        uint8_t order = 0;
                        if (len == 1 && node->getU8(order)) {
                            item.top_order = static_cast<int8_t>(order);
                        }
                        break;
                    }
                    case OtbAttribute::Writeable3: {
                        uint16_t read_only_id = 0;
                        uint16_t max_len = 0;
                        if (len == 4 && node->getU16(read_only_id) && node->getU16(max_len)) {
                            item.maxTextLen = max_len;
                            has_writeable3 = true;
                        }
                        break;
                    }
                    case OtbAttribute::TradeAs: {
                        uint16_t ware_id = 0;
                        if (len == 2 && node->getU16(ware_id)) {
                            item.wareId = ware_id;
                        }
                        break;
                    }
                    case OtbAttribute::Classification: {
                        uint8_t cls = 0;
                        if (len == 1 && node->getU8(cls)) {
                            item.classification = cls;
                        }
                        break;
                    }
                    default:
                        break;
                }

                const size_t consumed = before - node->bytesRemaining();
                if (consumed < len) {
                    node->skip(len - consumed);
                }
            }

            if (!has_writeable3) {
                if (max_read_write_chars.has_value()) {
                    item.maxTextLen = *max_read_write_chars;
                } else if (max_read_chars.has_value()) {
                    item.maxTextLen = *max_read_chars;
                }
            }

            if (item.server_id > 0) {
                result.items.push_back(std::move(item));
            }

            ++item_count;
        } catch (const std::exception& e) {
            spdlog::warn("Error reading OTB item {}: {}", item_count, e.what());
        }
    }

    if (result.items.empty()) {
        result.error = "OTB file contains no valid items";
        return result;
    }

    spdlog::info("Loaded {} items from OTB", result.items.size());
    result.success = true;
    return result;
}

OtbVersionInfo OtbReader::readVersionInfo(const std::filesystem::path& path) {
    OtbVersionInfo info;

    try {
        DiskNodeFileReadHandle file(path, {"OTBI", std::string(4, '\0')});
        if (!file.isOk()) {
            return info;
        }

        BinaryNode* root = file.getRootNode();
        if (!root) {
            return info;
        }

        parseRootVersion(root, info);
    } catch (const std::exception& e) {
        spdlog::warn("OtbReader: Failed to read version info from '{}': {}",
                     Utils::fromUtf8Path(path), e.what());
        info.valid = false;
    }

    return info;
}

} // namespace IO
} // namespace MapEditor
