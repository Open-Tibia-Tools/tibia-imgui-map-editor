#include "AppearancesCodec.h"
#include "ProtobufWire.h"

namespace MapEditor::IO {
namespace {

[[nodiscard]] bool readSingleU32Message(std::span<const uint8_t> bytes,
                                        uint32_t target_field,
                                        std::optional<uint32_t>& out,
                                        std::string& error) {
    ProtobufWireReader reader(bytes);
    while (!reader.eof()) {
        uint32_t field = 0;
        WireType wire = WireType::Varint;
        if (!reader.readTag(field, wire)) {
            error = "Invalid tag in protobuf submessage.";
            return false;
        }
        if (field == target_field && wire == WireType::Varint) {
            uint32_t v = 0;
            if (!reader.readVarint32(v)) return false;
            out = v;
        } else if (!reader.skipField(wire)) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool readSingleI32Message(std::span<const uint8_t> bytes,
                                        uint32_t target_field,
                                        std::optional<int32_t>& out,
                                        std::string& error) {
    ProtobufWireReader reader(bytes);
    while (!reader.eof()) {
        uint32_t field = 0;
        WireType wire = WireType::Varint;
        if (!reader.readTag(field, wire)) {
            error = "Invalid tag in protobuf submessage.";
            return false;
        }
        if (field == target_field && wire == WireType::Varint) {
            int32_t v = 0;
            if (!reader.readInt32(v)) return false;
            out = v;
        } else if (!reader.skipField(wire)) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool decodeTwoU32Message(std::span<const uint8_t> bytes,
                                         std::optional<uint32_t>& f1,
                                         std::optional<uint32_t>& f2,
                                         std::string& error) {
    ProtobufWireReader reader(bytes);
    while (!reader.eof()) {
        uint32_t field = 0;
        WireType wire = WireType::Varint;
        if (!reader.readTag(field, wire)) {
            error = "Invalid tag in 2-field protobuf submessage.";
            return false;
        }
        if (wire == WireType::Varint && (field == 1 || field == 2)) {
            uint32_t v = 0;
            if (!reader.readVarint32(v)) return false;
            if (field == 1) f1 = v;
            else f2 = v;
        } else if (!reader.skipField(wire)) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool decodeShift(std::span<const uint8_t> bytes, ProtobufShift& out, std::string& error) {
    ProtobufWireReader reader(bytes);
    while (!reader.eof()) {
        uint32_t field = 0;
        WireType wire = WireType::Varint;
        if (!reader.readTag(field, wire)) {
            error = "Invalid tag in Shift.";
            return false;
        }
        if (wire == WireType::Varint && (field == 1 || field == 2)) {
            int32_t v = 0;
            if (!reader.readInt32(v)) return false;
            if (field == 1) out.x = v;
            else out.y = v;
        } else if (!reader.skipField(wire)) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool decodeMarket(std::span<const uint8_t> bytes, ProtobufMarketData& out, std::string& error) {
    ProtobufWireReader reader(bytes);
    while (!reader.eof()) {
        uint32_t field = 0;
        WireType wire = WireType::Varint;
        if (!reader.readTag(field, wire)) {
            error = "Invalid tag in Market.";
            return false;
        }
        switch (field) {
            case 1:
                if (wire == WireType::Varint) {
                    int32_t v = 0;
                    if (!reader.readInt32(v)) return false;
                    out.category = static_cast<PbItemCategory>(v);
                } else if (!reader.skipField(wire)) return false;
                break;
            case 2:
            case 3:
            case 6:
                if (wire == WireType::Varint) {
                    uint32_t v = 0;
                    if (!reader.readVarint32(v)) return false;
                    if (field == 2) out.tradeAsObjectId = v;
                    else if (field == 3) out.showAsObjectId = v;
                    else out.minimumLevel = v;
                } else if (!reader.skipField(wire)) return false;
                break;
            case 4:
                if (wire == WireType::LengthDelimited) {
                    std::string s;
                    if (!reader.readString(s)) return false;
                    out.name = std::move(s);
                } else if (!reader.skipField(wire)) return false;
                break;
            case 5:
                if (wire == WireType::Varint) {
                    int32_t v = 0;
                    if (!reader.readInt32(v)) return false;
                    out.restrictToProfession.push_back(static_cast<PbPlayerProfession>(v));
                } else if (wire == WireType::LengthDelimited) {
                    std::span<const uint8_t> packed;
                    if (!reader.readBytes(packed)) return false;
                    ProtobufWireReader sub(packed);
                    while (!sub.eof()) {
                        int32_t v = 0;
                        if (!sub.readInt32(v)) return false;
                        out.restrictToProfession.push_back(static_cast<PbPlayerProfession>(v));
                    }
                } else if (!reader.skipField(wire)) return false;
                break;
            default:
                if (!reader.skipField(wire)) return false;
                break;
        }
    }
    return true;
}

[[nodiscard]] bool decodeNpcSale(std::span<const uint8_t> bytes, ProtobufNpcSaleEntry& out, std::string& error) {
    ProtobufWireReader reader(bytes);
    while (!reader.eof()) {
        uint32_t field = 0;
        WireType wire = WireType::Varint;
        if (!reader.readTag(field, wire)) {
            error = "Invalid tag in NpcSaleData.";
            return false;
        }
        switch (field) {
            case 1:
            case 2:
            case 6:
                if (wire == WireType::LengthDelimited) {
                    std::string s;
                    if (!reader.readString(s)) return false;
                    if (field == 1) out.name = std::move(s);
                    else if (field == 2) out.location = std::move(s);
                    else out.currencyQuestFlagDisplayName = std::move(s);
                } else if (!reader.skipField(wire)) return false;
                break;
            case 3:
            case 4:
            case 5:
                if (wire == WireType::Varint) {
                    uint32_t v = 0;
                    if (!reader.readVarint32(v)) return false;
                    if (field == 3) out.salePrice = v;
                    else if (field == 4) out.buyPrice = v;
                    else out.currencyObjectTypeId = v;
                } else if (!reader.skipField(wire)) return false;
                break;
            default:
                if (!reader.skipField(wire)) return false;
                break;
        }
    }
    return true;
}

[[nodiscard]] bool decodeWingsOffset(std::span<const uint8_t> bytes, ProtobufWingsOffset& out, std::string& error) {
    ProtobufWireReader reader(bytes);
    while (!reader.eof()) {
        uint32_t field = 0;
        WireType wire = WireType::Varint;
        if (!reader.readTag(field, wire)) {
            error = "Invalid tag in WingsOffset.";
            return false;
        }
        if (wire == WireType::Varint && field >= 1 && field <= 8) {
            int32_t v = 0;
            if (!reader.readInt32(v)) return false;
            switch (field) {
                case 1: out.northX = v; break;
                case 2: out.northY = v; break;
                case 3: out.eastX = v; break;
                case 4: out.eastY = v; break;
                case 5: out.southX = v; break;
                case 6: out.southY = v; break;
                case 7: out.westX = v; break;
                case 8: out.westY = v; break;
            }
        } else if (!reader.skipField(wire)) {
            return false;
        }
    }
    return true;
}

bool applyBoolFlag(uint32_t field, bool value, ProtobufAppearanceFlags& out) noexcept {
    switch (field) {
        case 2: out.clip = value; return true;
        case 3: out.bottom = value; return true;
        case 4: out.top = value; return true;
        case 5: out.container = value; return true;
        case 6: out.cumulative = value; return true;
        case 7: out.usable = value; return true;
        case 8: out.forceuse = value; return true;
        case 9: out.multiuse = value; return true;
        case 12: out.liquidpool = value; return true;
        case 13: out.unpass = value; return true;
        case 14: out.unmove = value; return true;
        case 15: out.unsight = value; return true;
        case 16: out.avoid = value; return true;
        case 17: out.noMovementAnimation = value; return true;
        case 18: out.take = value; return true;
        case 19: out.liquidcontainer = value; return true;
        case 20: out.hang = value; return true;
        case 22: out.rotate = value; return true;
        case 24: out.dontHide = value; return true;
        case 25: out.translucent = value; return true;
        case 28: out.lyingObject = value; return true;
        case 29: out.animateAlways = value; return true;
        case 32: out.fullbank = value; return true;
        case 33: out.ignoreLook = value; return true;
        case 37: out.wrap = value; return true;
        case 38: out.unwrap = value; return true;
        case 39: out.topeffect = value; return true;
        case 42: out.corpse = value; return true;
        case 43: out.playerCorpse = value; return true;
        case 45: out.ammo = value; return true;
        case 46: out.showOffSocket = value; return true;
        case 47: out.reportable = value; return true;
        case 49: out.reverseAddonsEast = value; return true;
        case 50: out.reverseAddonsWest = value; return true;
        case 51: out.reverseAddonsSouth = value; return true;
        case 52: out.reverseAddonsNorth = value; return true;
        case 53: out.wearout = value; return true;
        case 54: out.clockexpire = value; return true;
        case 55: out.expire = value; return true;
        case 56: out.expirestop = value; return true;
        case 57: out.decoItemKit = value; return true;
        case 59: out.dualWielding = value; return true;
        case 70: out.hookSouth = value; return true;
        case 71: out.hookEast = value; return true;
        default: return false;
    }
}

[[nodiscard]] bool decodeLengthDelimitedFlag(uint32_t field,
                                             std::span<const uint8_t> sub,
                                             ProtobufAppearanceFlags& out,
                                             std::string& error) {
    switch (field) {
        case 1: { ProtobufBank b; if (!readSingleU32Message(sub, 1, b.waypoints, error)) return false; out.bank = b; return true; }
        case 10: { ProtobufWrite w; if (!readSingleU32Message(sub, 1, w.maxTextLength, error)) return false; out.write = w; return true; }
        case 11: { ProtobufWriteOnce w; if (!readSingleU32Message(sub, 1, w.maxTextLengthOnce, error)) return false; out.writeOnce = w; return true; }
        case 21: {
            std::optional<int32_t> dir;
            if (!readSingleI32Message(sub, 1, dir, error)) return false;
            ProtobufHook h;
            if (dir.has_value()) h.direction = static_cast<PbHookType>(*dir);
            out.hook = h;
            return true;
        }
        case 23: { ProtobufLight l; if (!decodeTwoU32Message(sub, l.brightness, l.color, error)) return false; out.light = l; return true; }
        case 26: { ProtobufShift s; if (!decodeShift(sub, s, error)) return false; out.shift = s; return true; }
        case 27: { ProtobufHeight h; if (!readSingleU32Message(sub, 1, h.elevation, error)) return false; out.height = h; return true; }
        case 30: { ProtobufAutomap a; if (!readSingleU32Message(sub, 1, a.color, error)) return false; out.automap = a; return true; }
        case 31: { ProtobufLenshelp l; if (!readSingleU32Message(sub, 1, l.id, error)) return false; out.lenshelp = l; return true; }
        case 34: { ProtobufClothes c; if (!readSingleU32Message(sub, 1, c.slot, error)) return false; out.clothes = c; return true; }
        case 35: {
            std::optional<int32_t> act;
            if (!readSingleI32Message(sub, 1, act, error)) return false;
            ProtobufDefaultAction da;
            if (act.has_value()) da.action = static_cast<PbPlayerAction>(*act);
            out.defaultAction = da;
            return true;
        }
        case 36: { ProtobufMarketData m; if (!decodeMarket(sub, m, error)) return false; out.market = std::move(m); return true; }
        case 40: { ProtobufNpcSaleEntry n; if (!decodeNpcSale(sub, n, error)) return false; out.npcSaleData.push_back(std::move(n)); return true; }
        case 41: { ProtobufChangedToExpire c; if (!readSingleU32Message(sub, 1, c.formerObjectTypeId, error)) return false; out.changedToExpire = c; return true; }
        case 44: { ProtobufCyclopedia c; if (!readSingleU32Message(sub, 1, c.cyclopediaType, error)) return false; out.cyclopediaItem = c; return true; }
        case 48: { ProtobufUpgradeClassification u; if (!readSingleU32Message(sub, 1, u.upgradeClassification, error)) return false; out.upgradeClassification = u; return true; }
        case 58: { ProtobufSkillWheelGem g; if (!decodeTwoU32Message(sub, g.gemQualityId, g.vocationId, error)) return false; out.skillwheelGem = g; return true; }
        case 60: { ProtobufImbueable i; if (!readSingleU32Message(sub, 1, i.slotCount, error)) return false; out.imbueable = i; return true; }
        case 61: { ProtobufProficiency p; if (!readSingleU32Message(sub, 1, p.proficiencyId, error)) return false; out.proficiency = p; return true; }
        case 62: {
            ProtobufWireReader sub_reader(sub);
            while (!sub_reader.eof()) {
                int32_t v = 0;
                if (!sub_reader.readInt32(v)) return false;
                out.restrictToVocation.push_back(static_cast<PbPlayerProfession>(v));
            }
            return true;
        }
        case 72: { ProtobufTransparencyLevel t; if (!readSingleU32Message(sub, 1, t.level, error)) return false; out.transparencyLevel = t; return true; }
        case 100: { ProtobufWingsOffset w; if (!decodeWingsOffset(sub, w, error)) return false; out.wingsOffset = w; return true; }
        default:
            return true;
    }
}

} // namespace

namespace detail {

bool decodeAppearanceFlags(std::span<const uint8_t> bytes,
                           ProtobufAppearanceFlags& out,
                           std::string& error) {
    ProtobufWireReader reader(bytes);
    while (!reader.eof()) {
        uint32_t field = 0;
        WireType wire = WireType::Varint;
        if (!reader.readTag(field, wire)) {
            error = "Invalid tag in AppearanceFlags.";
            return false;
        }

        if (wire == WireType::Varint) {
            if (field == 62) {
                int32_t v = 0;
                if (!reader.readInt32(v)) return false;
                out.restrictToVocation.push_back(static_cast<PbPlayerProfession>(v));
            } else if (field == 63) {
                uint32_t v = 0;
                if (!reader.readVarint32(v)) return false;
                out.minimumLevel = v;
            } else if (field == 64) {
                int32_t v = 0;
                if (!reader.readInt32(v)) return false;
                out.weaponType = static_cast<PbWeaponType>(v);
            } else {
                bool b = false;
                if (!reader.readBool(b)) return false;
                applyBoolFlag(field, b, out);
            }
        } else if (wire == WireType::LengthDelimited) {
            std::span<const uint8_t> sub;
            if (!reader.readBytes(sub)) return false;
            if (!decodeLengthDelimitedFlag(field, sub, out, error)) return false;
        } else if (!reader.skipField(wire)) {
            error = "Failed to skip field in AppearanceFlags.";
            return false;
        }
    }
    return true;
}

} // namespace detail
} // namespace MapEditor::IO
