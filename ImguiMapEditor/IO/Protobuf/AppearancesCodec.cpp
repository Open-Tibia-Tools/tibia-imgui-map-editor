#include "AppearancesCodec.h"
#include "ProtobufWire.h"
#include "Utils/PathUtf8.h"

#include <format>
#include <fstream>
#include <limits>

namespace MapEditor::IO {
namespace {

[[nodiscard]] bool decodeSpritePhase(std::span<const uint8_t> bytes,
                                     ProtobufSpritePhase& out,
                                     std::string& error) {
    ProtobufWireReader reader(bytes);
    while (!reader.eof()) {
        uint32_t field = 0;
        WireType wire = WireType::Varint;
        if (!reader.readTag(field, wire)) {
            error = "Invalid tag in SpritePhase.";
            return false;
        }
        switch (field) {
            case 1:
                if (wire == WireType::Varint) {
                    uint32_t v = 0;
                    if (!reader.readVarint32(v)) return false;
                    out.durationMin = v;
                } else if (!reader.skipField(wire)) return false;
                break;
            case 2:
                if (wire == WireType::Varint) {
                    uint32_t v = 0;
                    if (!reader.readVarint32(v)) return false;
                    out.durationMax = v;
                } else if (!reader.skipField(wire)) return false;
                break;
            default:
                if (!reader.skipField(wire)) {
                    error = "Failed to skip unknown field in SpritePhase.";
                    return false;
                }
                break;
        }
    }
    return true;
}

[[nodiscard]] bool decodeSpriteAnimation(std::span<const uint8_t> bytes,
                                         ProtobufSpriteAnimation& out,
                                         std::string& error) {
    ProtobufWireReader reader(bytes);
    while (!reader.eof()) {
        uint32_t field = 0;
        WireType wire = WireType::Varint;
        if (!reader.readTag(field, wire)) {
            error = "Invalid tag in SpriteAnimation.";
            return false;
        }
        switch (field) {
            case 1:
                if (wire == WireType::Varint) {
                    uint32_t v = 0;
                    if (!reader.readVarint32(v)) return false;
                    out.defaultStartPhase = v;
                } else if (!reader.skipField(wire)) return false;
                break;
            case 2:
                if (wire == WireType::Varint) {
                    bool v = false;
                    if (!reader.readBool(v)) return false;
                    out.synchronized = v;
                } else if (!reader.skipField(wire)) return false;
                break;
            case 3:
                if (wire == WireType::Varint) {
                    bool v = false;
                    if (!reader.readBool(v)) return false;
                    out.randomStartPhase = v;
                } else if (!reader.skipField(wire)) return false;
                break;
            case 4:
                if (wire == WireType::Varint) {
                    int32_t v = 0;
                    if (!reader.readInt32(v)) return false;
                    out.loopType = static_cast<PbAnimationLoopType>(v);
                } else if (!reader.skipField(wire)) return false;
                break;
            case 5:
                if (wire == WireType::Varint) {
                    uint32_t v = 0;
                    if (!reader.readVarint32(v)) return false;
                    out.loopCount = v;
                } else if (!reader.skipField(wire)) return false;
                break;
            case 6:
                if (wire == WireType::LengthDelimited) {
                    std::span<const uint8_t> sub;
                    if (!reader.readBytes(sub)) return false;
                    ProtobufSpritePhase phase;
                    if (!decodeSpritePhase(sub, phase, error)) return false;
                    out.spritePhases.push_back(std::move(phase));
                } else if (!reader.skipField(wire)) return false;
                break;
            default:
                if (!reader.skipField(wire)) {
                    error = "Failed to skip unknown field in SpriteAnimation.";
                    return false;
                }
                break;
        }
    }
    return true;
}

[[nodiscard]] bool decodeBox(std::span<const uint8_t> bytes,
                             ProtobufBox& out,
                             std::string& error) {
    ProtobufWireReader reader(bytes);
    while (!reader.eof()) {
        uint32_t field = 0;
        WireType wire = WireType::Varint;
        if (!reader.readTag(field, wire)) {
            error = "Invalid tag in Box.";
            return false;
        }
        if (wire == WireType::Varint && field >= 1 && field <= 4) {
            uint32_t v = 0;
            if (!reader.readVarint32(v)) return false;
            if (field == 1) out.x = v;
            else if (field == 2) out.y = v;
            else if (field == 3) out.width = v;
            else out.height = v;
        } else if (!reader.skipField(wire)) {
            error = "Failed to skip field in Box.";
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool decodeSpriteInfo(std::span<const uint8_t> bytes,
                                    ProtobufSpriteInfo& out,
                                    std::string& error) {
    ProtobufWireReader reader(bytes);
    while (!reader.eof()) {
        uint32_t field = 0;
        WireType wire = WireType::Varint;
        if (!reader.readTag(field, wire)) {
            error = "Invalid tag in SpriteInfo.";
            return false;
        }
        switch (field) {
            case 1:
            case 2:
            case 3:
            case 4:
            case 7:
                if (wire == WireType::Varint) {
                    uint32_t v = 0;
                    if (!reader.readVarint32(v)) return false;
                    if (field == 1) out.patternWidth = v;
                    else if (field == 2) out.patternHeight = v;
                    else if (field == 3) out.patternDepth = v;
                    else if (field == 4) out.layers = v;
                    else out.boundingSquare = v;
                } else if (!reader.skipField(wire)) return false;
                break;
            case 5:
                if (wire == WireType::Varint) {
                    uint32_t sid = 0;
                    if (!reader.readVarint32(sid)) return false;
                    out.spriteIds.push_back(sid);
                } else if (wire == WireType::LengthDelimited) {
                    std::span<const uint8_t> packed;
                    if (!reader.readBytes(packed)) return false;
                    ProtobufWireReader sub_reader(packed);
                    while (!sub_reader.eof()) {
                        uint32_t sid = 0;
                        if (!sub_reader.readVarint32(sid)) {
                            error = "Invalid packed sprite_id in SpriteInfo.";
                            return false;
                        }
                        out.spriteIds.push_back(sid);
                    }
                } else if (!reader.skipField(wire)) return false;
                break;
            case 6:
                if (wire == WireType::LengthDelimited) {
                    std::span<const uint8_t> sub;
                    if (!reader.readBytes(sub)) return false;
                    ProtobufSpriteAnimation anim;
                    if (!decodeSpriteAnimation(sub, anim, error)) return false;
                    out.animation = std::move(anim);
                } else if (!reader.skipField(wire)) return false;
                break;
            case 8:
                if (wire == WireType::Varint) {
                    bool v = false;
                    if (!reader.readBool(v)) return false;
                    out.isOpaque = v;
                } else if (!reader.skipField(wire)) return false;
                break;
            case 9:
                if (wire == WireType::LengthDelimited) {
                    std::span<const uint8_t> sub;
                    if (!reader.readBytes(sub)) return false;
                    ProtobufBox box;
                    if (!decodeBox(sub, box, error)) return false;
                    out.boundingBoxPerDirection.push_back(std::move(box));
                } else if (!reader.skipField(wire)) return false;
                break;
            default:
                if (!reader.skipField(wire)) {
                    error = "Failed to skip unknown field in SpriteInfo.";
                    return false;
                }
                break;
        }
    }
    return true;
}

[[nodiscard]] bool decodeFrameGroup(std::span<const uint8_t> bytes,
                                    ProtobufFrameGroup& out,
                                    std::string& error) {
    ProtobufWireReader reader(bytes);
    while (!reader.eof()) {
        uint32_t field = 0;
        WireType wire = WireType::Varint;
        if (!reader.readTag(field, wire)) {
            error = "Invalid tag in FrameGroup.";
            return false;
        }
        switch (field) {
            case 1:
                if (wire == WireType::Varint) {
                    int32_t v = 0;
                    if (!reader.readInt32(v)) return false;
                    out.fixedFrameGroup = static_cast<PbFixedFrameGroup>(v);
                } else if (!reader.skipField(wire)) return false;
                break;
            case 2:
                if (wire == WireType::Varint) {
                    uint32_t v = 0;
                    if (!reader.readVarint32(v)) return false;
                    out.id = v;
                } else if (!reader.skipField(wire)) return false;
                break;
            case 3:
                if (wire == WireType::LengthDelimited) {
                    std::span<const uint8_t> sub;
                    if (!reader.readBytes(sub)) return false;
                    ProtobufSpriteInfo info;
                    if (!decodeSpriteInfo(sub, info, error)) return false;
                    out.spriteInfo = std::move(info);
                } else if (!reader.skipField(wire)) return false;
                break;
            default:
                if (!reader.skipField(wire)) {
                    error = "Failed to skip unknown field in FrameGroup.";
                    return false;
                }
                break;
        }
    }
    return true;
}

[[nodiscard]] bool decodeAppearance(std::span<const uint8_t> bytes,
                                    ProtobufAppearance& out,
                                    std::string& error) {
    ProtobufWireReader reader(bytes);
    while (!reader.eof()) {
        uint32_t field = 0;
        WireType wire = WireType::Varint;
        if (!reader.readTag(field, wire)) {
            error = "Invalid tag in Appearance.";
            return false;
        }
        switch (field) {
            case 1:
                if (wire == WireType::Varint) {
                    uint32_t v = 0;
                    if (!reader.readVarint32(v)) return false;
                    out.id = v;
                } else if (!reader.skipField(wire)) return false;
                break;
            case 2:
                if (wire == WireType::LengthDelimited) {
                    std::span<const uint8_t> sub;
                    if (!reader.readBytes(sub)) return false;
                    ProtobufFrameGroup fg;
                    if (!decodeFrameGroup(sub, fg, error)) return false;
                    out.frameGroups.push_back(std::move(fg));
                } else if (!reader.skipField(wire)) return false;
                break;
            case 3:
                if (wire == WireType::LengthDelimited) {
                    std::span<const uint8_t> sub;
                    if (!reader.readBytes(sub)) return false;
                    ProtobufAppearanceFlags flags;
                    if (!detail::decodeAppearanceFlags(sub, flags, error)) return false;
                    out.flags = std::move(flags);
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
                if (wire == WireType::LengthDelimited) {
                    std::string s;
                    if (!reader.readString(s)) return false;
                    out.description = std::move(s);
                } else if (!reader.skipField(wire)) return false;
                break;
            default:
                if (!reader.skipField(wire)) {
                    error = "Failed to skip unknown field in Appearance.";
                    return false;
                }
                break;
        }
    }
    return true;
}

[[nodiscard]] bool decodeSpecialMeaningIds(std::span<const uint8_t> bytes,
                                           SpecialMeaningIds& out,
                                           std::string& error) {
    ProtobufWireReader reader(bytes);
    while (!reader.eof()) {
        uint32_t field = 0;
        WireType wire = WireType::Varint;
        if (!reader.readTag(field, wire)) {
            error = "Invalid tag in SpecialMeaningAppearanceIds.";
            return false;
        }
        if (wire == WireType::Varint && field >= 1 && field <= 8) {
            uint32_t v = 0;
            if (!reader.readVarint32(v)) return false;
            switch (field) {
                case 1: out.goldCoinId = v; break;
                case 2: out.platinumCoinId = v; break;
                case 3: out.crystalCoinId = v; break;
                case 4: out.tibiaCoinId = v; break;
                case 5: out.stampedLetterId = v; break;
                case 6: out.supplyStashId = v; break;
                case 7: out.standardRewardChestId = v; break;
                case 8: out.blankImbuementScrollId = v; break;
            }
        } else if (!reader.skipField(wire)) {
            error = "Failed to skip field in SpecialMeaningAppearanceIds.";
            return false;
        }
    }
    return true;
}

} // namespace

bool AppearancesCodec::loadFromBytes(std::span<const uint8_t> bytes,
                                     ProtobufAppearancesDocument& out,
                                     std::string& error) {
    out = {};
    error.clear();
    if (bytes.size() > 65536u) {
        out.objects.reserve(bytes.size() / 96u);
        out.outfits.reserve(2048u);
        out.effects.reserve(512u);
        out.missiles.reserve(256u);
    }

    ProtobufWireReader reader(bytes);
    while (!reader.eof()) {
        uint32_t field = 0;
        WireType wire = WireType::Varint;
        if (!reader.readTag(field, wire)) {
            error = std::format("Invalid protobuf tag in Appearances at byte {}.", reader.position());
            out = {};
            return false;
        }

        if (wire == WireType::LengthDelimited && field >= 1 && field <= 4) {
            std::span<const uint8_t> sub;
            if (!reader.readBytes(sub)) {
                error = "Truncated Appearance entry in Appearances.";
                out = {};
                return false;
            }
            ProtobufAppearance item;
            if (!decodeAppearance(sub, item, error)) {
                out = {};
                return false;
            }
            switch (field) {
                case 1: out.objects.push_back(std::move(item)); break;
                case 2: out.outfits.push_back(std::move(item)); break;
                case 3: out.effects.push_back(std::move(item)); break;
                case 4: out.missiles.push_back(std::move(item)); break;
            }
        } else if (wire == WireType::LengthDelimited && field == 5) {
            std::span<const uint8_t> sub;
            if (!reader.readBytes(sub)) {
                error = "Truncated SpecialMeaningAppearanceIds in Appearances.";
                out = {};
                return false;
            }
            SpecialMeaningIds ids;
            if (!decodeSpecialMeaningIds(sub, ids, error)) {
                out = {};
                return false;
            }
            out.specialMeaningAppearanceIds = std::move(ids);
        } else if (!reader.skipField(wire)) {
            error = "Failed to skip unknown field in Appearances.";
            out = {};
            return false;
        }
    }

    return true;
}

bool AppearancesCodec::loadFromFile(const std::filesystem::path& path,
                                    ProtobufAppearancesDocument& out,
                                    std::string& error) {
    out = {};
    error.clear();

    const std::string path_utf8 = Utils::fromUtf8Path(path);
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        error = std::format("Failed to open '{}' for reading.", path_utf8);
        return false;
    }

    const std::ifstream::pos_type end_pos = in.tellg();
    if (end_pos < std::ifstream::pos_type{0}) {
        error = std::format("Failed to determine file size of '{}'.", path_utf8);
        return false;
    }

    const auto file_size = static_cast<uint64_t>(end_pos);
    if (file_size > static_cast<uint64_t>(std::numeric_limits<int>::max())) {
        error = std::format("Protobuf appearances file '{}' exceeds maximum supported size.", path_utf8);
        return false;
    }

    std::vector<uint8_t> bytes(static_cast<size_t>(file_size));
    in.seekg(0, std::ios::beg);
    if (!bytes.empty()) {
        in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!in) {
            error = std::format("Failed to read protobuf appearances file '{}'.", path_utf8);
            return false;
        }
    }

    return loadFromBytes(bytes, out, error);
}

} // namespace MapEditor::IO
