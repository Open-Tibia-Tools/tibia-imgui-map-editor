#include "OtbmIdConverter.h"
#include "OtbmReader.h"
#include "../Compression/GzipCodec.h"
#include "../NodeFileReader.h"
#include "../NodeFileWriter.h"
#include "../SidecarPathUtils.h"
#include "../Zones/IZoneCodec.h"
#include "../Zones/ZoneCodecRegistry.h"
#include "Core/FlatHashMap.h"
#include "Domain/FormatRules.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/Position.h"
#include "Utils/AsciiStringUtils.h"
#include <algorithm>
#include <bit>
#include <cstring>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <spdlog/spdlog.h>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <vector>

namespace MapEditor::IO {
namespace {

constexpr int kMaxConvertDepth = 512;

enum class AttrMapWireType : uint8_t { String = 1, Integer = 2, Float = 3, Boolean = 4, Double = 5 };

struct ConvertContext {
    ConversionDirection direction = ConversionDirection::ServerToClient;
    const Domain::ItemDefinitionStore* client_data = nullptr;
    const ZoneCodecRegistry* zone_codecs = nullptr;
    Domain::OtbmHeaderFacts header_facts;
    Domain::EffectiveFormatRules rules;
    bool has_explicit_rules = false;
    uint32_t otbm_version = 0;
    bool root_version_parsed = false;
    Domain::Position current_area_base{};
    size_t items_converted = 0;
    size_t items_skipped = 0;
    size_t ambiguous_client_to_server_count = 0;
    std::unordered_set<uint32_t> ambiguous_client_ids;
    std::string error;
    std::vector<std::string> warnings;

    [[nodiscard]] bool supportsAttributeMap() const noexcept {
        return rules.allowsItemAttr(Domain::ItemAttrMask::AttributeMap);
    }
};

void refreshInferredRules(ConvertContext& ctx) noexcept {
    if (ctx.has_explicit_rules) {
        return;
    }
    Domain::MapFormatProfile profile =
        Domain::inferHeaderFormatProfile(ctx.header_facts);
    // Offline ID conversion inspects only the raw OTBM binary stream without
    // sidecar detection; treat uncompressed OTBM V4 (raw=3, RME/OTServ/Canary
    // AttributeMap header) as AttributeMap-capable even on legacy 3.x item
    // headers so valid V4 maps are not rejected during offline conversion.
    if (profile.otbm_version == Domain::OtbmVersion::V4 &&
        !ctx.header_facts.is_compressed) {
        profile.server_family = Domain::ServerFamily::Canary;
        profile.use_attribute_map = true;
    }
    ctx.rules = Domain::resolveFormatRules(
        profile, nullptr, ctx.header_facts.items_major,
        ctx.header_facts.items_minor);
}

struct AttrMapEntry {
    std::string key;
    uint8_t type = 0;
    std::string raw_value;
};

struct ParsedItemAttrs {
    std::string_view prefix, suffix;
    std::vector<AttrMapEntry> entries;
    bool has_attr_map = false;
};

const Domain::ItemType* lookupInputItemType(uint32_t id, const ConvertContext& ctx) {
    if (id == 0 || !ctx.client_data) return nullptr;
    return ctx.direction == ConversionDirection::ServerToClient
               ? ctx.client_data->getItemTypeByServerId(id)
               : ctx.client_data->getItemTypeByClientId(id);
}

uint32_t convertId(uint32_t id, ConvertContext& ctx) {
    if (id == 0 || !ctx.client_data) return id;
    if (ctx.direction == ConversionDirection::ServerToClient) {
        if (const auto* t = ctx.client_data->getItemTypeByServerId(id); t && t->client_id > 0) {
            ctx.items_converted++;
            return t->client_id;
        }
    } else if (const auto* t = ctx.client_data->getItemTypeByClientId(id); t && t->server_id > 0) {
        ctx.items_converted++;
        if (ctx.ambiguous_client_ids.contains(id)) {
            ctx.ambiguous_client_to_server_count++;
        }
        return t->server_id;
    }
    ctx.items_skipped++;
    return id;
}

bool needsV1InlineCount(uint32_t id, const ConvertContext& ctx) {
    if (ctx.otbm_version != static_cast<uint32_t>(OtbmVersion::V1)) return false;
    const auto* t = lookupInputItemType(id, ctx);
    return t && (t->isStackable() || t->isSplash() || t->isFluidContainer());
}

template <typename T>
bool readPod(std::string_view buf, size_t& off, T& out) {
    if (off > buf.size() || sizeof(T) > buf.size() - off) return false;
    std::memcpy(&out, buf.data() + off, sizeof(T));
    off += sizeof(T);
    return true;
}

bool readStr16(std::string_view buf, size_t& off, std::string* out) {
    uint16_t len = 0;
    if (!readPod(buf, off, len) || len > buf.size() - off) return false;
    if (out) out->assign(buf.data() + off, len);
    off += len;
    return true;
}

bool isSplitSpawnName(std::string_view name) noexcept {
    return Utils::endsWithInsensitive(name, "-monster.xml") ||
           Utils::endsWithInsensitive(name, "-monsters.xml") ||
           Utils::endsWithInsensitive(name, "-npc.xml") ||
           Utils::endsWithInsensitive(name, "-npcs.xml") ||
           Utils::endsWithInsensitive(name, "-spawn-npc.xml");
}

void inspectMapDataHeaderAttrs(std::string_view raw, ConvertContext& ctx) {
    size_t off = 0;
    while (off < raw.size()) {
        uint8_t attr = 0;
        if (!readPod(raw, off, attr)) {
            break;
        }
        std::string value;
        switch (static_cast<OtbmAttribute>(attr)) {
            case OtbmAttribute::Description:
            case OtbmAttribute::ExtFile:
            case OtbmAttribute::ExtHouseFile:
                if (!readStr16(raw, off, nullptr)) return;
                break;
            case OtbmAttribute::ExtSpawnFile:
                if (!readStr16(raw, off, &value)) return;
                if (isSafeSidecarPath(value) && isSplitSpawnName(value)) {
                    ctx.header_facts.has_explicit_split_spawn = true;
                }
                break;
            case OtbmAttribute::ExtSpawnNpcFile:
                if (!readStr16(raw, off, &value)) return;
                if (isSafeSidecarPath(value)) {
                    ctx.header_facts.has_ext_spawn_npc_file = true;
                    ctx.header_facts.has_explicit_split_spawn = true;
                }
                break;
            case OtbmAttribute::ExtZoneFile:
                if (!readStr16(raw, off, &value)) return;
                if (isSafeSidecarPath(value)) {
                    ctx.header_facts.has_ext_zone_file = true;
                }
                break;
            default:
                return;
        }
    }
}

// Item attributes ONLY (never called inside Tile attribute loop!)
size_t fixedItemAttrBytes(OtbmAttribute attr) {
    switch (attr) {
        case OtbmAttribute::Count: case OtbmAttribute::RuneCharges:
        case OtbmAttribute::HouseDoorId: case OtbmAttribute::Tier:
        case OtbmAttribute::DecayingState: return 1;
        case OtbmAttribute::Charges: case OtbmAttribute::ActionId:
        case OtbmAttribute::UniqueId: case OtbmAttribute::DepotId: return 2;
        case OtbmAttribute::Duration: case OtbmAttribute::WrittenDate:
        case OtbmAttribute::SleeperGuid: case OtbmAttribute::SleepStart: return 4;
        case OtbmAttribute::TeleportDest: return 5;
        case OtbmAttribute::PodiumOutfit: return 15;
        default: return 0;
    }
}

bool parseAttrMapRaw(std::string_view buf, size_t& off, std::vector<AttrMapEntry>& entries) {
    uint16_t count = 0;
    if (!readPod(buf, off, count)) return false;
    entries.clear();
    entries.reserve(count);
    for (uint16_t i = 0; i < count; ++i) {
        AttrMapEntry e;
        if (!readStr16(buf, off, &e.key) || !readPod(buf, off, e.type)) return false;
        const size_t val_start = off;
        if (e.type == static_cast<uint8_t>(AttrMapWireType::String)) {
            uint32_t len = 0;
            if (!readPod(buf, off, len) || len > buf.size() - off) return false;
            off += len;
        } else {
            const auto wt = static_cast<AttrMapWireType>(e.type);
            const size_t sz = (wt == AttrMapWireType::Integer || wt == AttrMapWireType::Float) ? 4
                            : (wt == AttrMapWireType::Boolean ? 1 : (wt == AttrMapWireType::Double ? 8 : 0));
            if (sz == 0 || sz > buf.size() - off) return false;
            off += sz;
        }
        e.raw_value.assign(buf.data() + val_start, off - val_start);
        entries.push_back(std::move(e));
    }
    return true;
}

bool scanItemAttributes(std::string_view raw, ParsedItemAttrs& out) {
    out = {};
    size_t off = 0;
    while (off < raw.size()) {
        const size_t attr_start = off;
        uint8_t raw_attr = 0;
        if (!readPod(raw, off, raw_attr)) return false;
        const auto attr = static_cast<OtbmAttribute>(raw_attr);
        if (const size_t fixed = fixedItemAttrBytes(attr); fixed > 0) {
            if (fixed > raw.size() - off) return false;
            off += fixed;
        } else if (attr == OtbmAttribute::Text || attr == OtbmAttribute::Desc ||
                   attr == OtbmAttribute::WrittenBy) {
            if (!readStr16(raw, off, nullptr)) return false;
        } else if (attr == OtbmAttribute::AttributeMap) {
            if (!parseAttrMapRaw(raw, off, out.entries)) return false;
            out.prefix = raw.substr(0, attr_start);
            out.suffix = raw.substr(off);
            out.has_attr_map = true;
            return true;
        } else {
            out.prefix = raw.substr(0, attr_start);
            out.suffix = raw.substr(attr_start);
            return true;
        }
    }
    out.prefix = raw;
    return true;
}

void setServerIdEntry(std::vector<AttrMapEntry>& entries, uint32_t id) {
    std::string raw(sizeof(id), '\0');
    std::memcpy(raw.data(), &id, sizeof(id));
    for (auto& e : entries) {
        if (e.key == "serverId") {
            e.type = static_cast<uint8_t>(AttrMapWireType::Integer);
            e.raw_value = std::move(raw);
            return;
        }
    }
    entries.insert(entries.begin(),
                   AttrMapEntry{"serverId", static_cast<uint8_t>(AttrMapWireType::Integer), std::move(raw)});
}

void writeParsedItemAttrs(NodeFileWriteHandle& writer, const ParsedItemAttrs& parsed, ConvertContext& ctx) {
    if (parsed.entries.size() > 0xFFFF) {
        ctx.error = "AttributeMap entry count exceeds 65535 during OTBM ID conversion";
        return;
    }
    if (!parsed.prefix.empty()) {
        writer.writeRAW(reinterpret_cast<const uint8_t*>(parsed.prefix.data()), parsed.prefix.size());
    }
    if (!parsed.entries.empty()) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::AttributeMap));
        writer.writeU16(static_cast<uint16_t>(parsed.entries.size()));
        for (const auto& e : parsed.entries) {
            writer.writeString(e.key);
            writer.writeU8(e.type);
            if (!e.raw_value.empty()) writer.writeRAW(e.raw_value);
        }
    }
    if (!parsed.suffix.empty()) {
        writer.writeRAW(reinterpret_cast<const uint8_t*>(parsed.suffix.data()), parsed.suffix.size());
    }
}

void processItemNode(BinaryNode* node, NodeFileWriteHandle& writer, ConvertContext& ctx) {
    uint16_t item_id = 0;
    if (!node->getU16(item_id)) return;

    std::string remaining_data;
    if (const size_t rem = node->bytesRemaining(); rem > 0) node->getRAW(remaining_data, rem);

    if (item_id != 0) {
        const uint32_t new_id = convertId(item_id, ctx);
        if (new_id <= 0xFFFF) {
            writer.writeU16(static_cast<uint16_t>(new_id));
            if (!remaining_data.empty()) writer.writeRAW(remaining_data);
            return;
        }
        if (!ctx.supportsAttributeMap()) {
            ctx.error = "Converted item ID " + std::to_string(new_id) +
                        " exceeds 65535 on an OTBM target without AttributeMap support";
            return;
        }
        ParsedItemAttrs parsed;
        if (!scanItemAttributes(remaining_data, parsed)) {
            ctx.error = "Cannot promote item ID " + std::to_string(item_id) + " -> " +
                        std::to_string(new_id) + ": malformed item attributes";
            return;
        }
        setServerIdEntry(parsed.entries, new_id);
        if (parsed.entries.size() > 0xFFFF) {
            ctx.error = "AttributeMap entry count exceeds 65535 while promoting item ID " + std::to_string(new_id);
            return;
        }
        writer.writeU16(0);
        writeParsedItemAttrs(writer, parsed, ctx);
        return;
    }

    ParsedItemAttrs parsed;
    uint32_t ext_id = 0;
    bool found_ext_id = false;
    if (scanItemAttributes(remaining_data, parsed) && parsed.has_attr_map) {
        for (const auto& e : parsed.entries) {
            if (e.key == "serverId" && e.type == static_cast<uint8_t>(AttrMapWireType::Integer) &&
                e.raw_value.size() == 4) {
                std::memcpy(&ext_id, e.raw_value.data(), sizeof(ext_id));
                found_ext_id = (ext_id > 0);
                break;
            }
        }
    }
    if (!found_ext_id) {
        if (!ctx.supportsAttributeMap()) {
            ctx.items_skipped++;
        }
        writer.writeU16(0);
        if (!remaining_data.empty()) writer.writeRAW(remaining_data);
        return;
    }

    const uint32_t new_id = convertId(ext_id, ctx);
    if (new_id <= 0xFFFF) {
        std::erase_if(parsed.entries, [](const AttrMapEntry& e) { return e.key == "serverId"; });
        writer.writeU16(static_cast<uint16_t>(new_id));
    } else {
        setServerIdEntry(parsed.entries, new_id);
        if (parsed.entries.size() > 0xFFFF) {
            ctx.error = "AttributeMap entry count exceeds 65535 while converting item ID " + std::to_string(new_id);
            return;
        }
        writer.writeU16(0);
    }
    writeParsedItemAttrs(writer, parsed, ctx);
}

bool forwardTileFlagCodecTrailingBytes(
    uint32_t flags,
    std::span<const uint8_t> payload,
    size_t& off,
    const Domain::Position& pos,
    NodeFileWriteHandle& writer,
    ConvertContext& ctx
) {
    if (!ctx.zone_codecs) {
        return true;
    }
    struct FlagCodecEntry {
        uint32_t mask = 0;
        const IZoneCodec* codec = nullptr;
    };
    std::vector<FlagCodecEntry> matched;
    for (const auto& codec_ptr : ctx.zone_codecs->all()) {
        if (!codec_ptr) continue;
        const uint32_t mask = codec_ptr->handledTileFlagMask();
        if (mask != 0u && (flags & mask) != 0u) {
            matched.push_back(FlagCodecEntry{mask, codec_ptr.get()});
        }
    }
    if (matched.empty()) {
        return true;
    }
    std::sort(matched.begin(), matched.end(),
              [](const FlagCodecEntry& a, const FlagCodecEntry& b) {
                  return std::countr_zero(a.mask) < std::countr_zero(b.mask);
              });

    std::vector<uint16_t> decoded_ids;
    for (const auto& entry : matched) {
        const size_t trail_start = off;
        decoded_ids.clear();
        if (!entry.codec->readOtbmTileFlagTrailingBytes(
                flags, payload, off, pos, decoded_ids, ctx.warnings)) {
            ctx.error = "Truncated zone trailing bytes in TileFlags attribute";
            return false;
        }
        if (off > trail_start) {
            writer.writeRAW(payload.data() + trail_start, off - trail_start);
        }
    }
    return true;
}

void processTileNode(BinaryNode* node, uint8_t node_type, NodeFileWriteHandle& writer, ConvertContext& ctx) {
    uint8_t x_off = 0, y_off = 0;
    if (!node->getU8(x_off) || !node->getU8(y_off)) return;
    writer.writeU8(x_off);
    writer.writeU8(y_off);

    if (node_type == static_cast<uint8_t>(OtbmNode::HouseTile)) {
        uint32_t house_id = 0;
        if (!node->getU32(house_id)) return;
        writer.writeU32(house_id);
    }

    const Domain::Position tile_pos(
        ctx.current_area_base.x + static_cast<int32_t>(x_off),
        ctx.current_area_base.y + static_cast<int32_t>(y_off),
        ctx.current_area_base.z);

    std::string raw_attrs;
    if (const size_t rem = node->bytesRemaining(); rem > 0) {
        node->getRAW(raw_attrs, rem);
    }
    const std::string_view attr_view(raw_attrs);
    const std::span<const uint8_t> attr_span(
        reinterpret_cast<const uint8_t*>(raw_attrs.data()), raw_attrs.size());

    std::vector<uint32_t> extended_inline_items;
    size_t off = 0;
    uint8_t raw_attr = 0;
    while (off < attr_view.size() && readPod(attr_view, off, raw_attr)) {
        const auto attr = static_cast<OtbmAttribute>(raw_attr);
        if (attr == OtbmAttribute::TileFlags) {
            uint32_t flags = 0;
            if (!readPod(attr_view, off, flags)) {
                ctx.error = "Truncated TileFlags attribute in tile node";
                return;
            }
            writer.writeU8(raw_attr);
            writer.writeU32(flags);
            if (!forwardTileFlagCodecTrailingBytes(flags, attr_span, off,
                                                   tile_pos, writer, ctx)) {
                return;
            }
        } else if (attr == OtbmAttribute::Item) {
            uint16_t item_id = 0;
            if (!readPod(attr_view, off, item_id)) {
                ctx.error = "Truncated inline Item attribute in tile node";
                return;
            }
            uint8_t v1_count = 0;
            const bool has_v1_count = needsV1InlineCount(item_id, ctx);
            if (has_v1_count && !readPod(attr_view, off, v1_count)) {
                ctx.error = "Truncated V1 inline item count in tile node";
                return;
            }
            const uint32_t new_id = convertId(item_id, ctx);
            if (new_id > 0xFFFF) {
                if (!ctx.supportsAttributeMap()) {
                    ctx.error = "Converted inline item ID " + std::to_string(new_id) +
                                " exceeds 65535 on an OTBM target without AttributeMap support";
                    return;
                }
                extended_inline_items.push_back(new_id);
            } else {
                writer.writeU8(raw_attr);
                writer.writeU16(static_cast<uint16_t>(new_id));
                if (has_v1_count) writer.writeU8(v1_count);
            }
        } else {
            writer.writeU8(raw_attr);
            if (off < attr_span.size()) {
                writer.writeRAW(attr_span.data() + off, attr_span.size() - off);
            }
            break;
        }
    }

    for (uint32_t ext_id : extended_inline_items) {
        writer.startNode(static_cast<uint8_t>(OtbmNode::Item));
        writer.writeU16(0);
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::AttributeMap));
        writer.writeU16(1);
        writer.writeString("serverId");
        writer.writeU8(static_cast<uint8_t>(AttrMapWireType::Integer));
        writer.writeU32(ext_id);
        writer.endNode();
    }
}

void copyRemaining(BinaryNode* node, NodeFileWriteHandle& writer) {
    if (const size_t rem = node->bytesRemaining(); rem > 0) {
        std::string data;
        if (node->getRAW(data, rem)) writer.writeRAW(data);
    }
}

void processNode(BinaryNode* node, NodeFileWriteHandle& writer, ConvertContext& ctx, int depth) {
    if (!ctx.error.empty()) return;
    if (depth >= kMaxConvertDepth) {
        ctx.error = "OTBM node nesting depth exceeded maximum (512)";
        return;
    }
    uint8_t node_type = 0;
    if (!node->getU8(node_type)) return;

    writer.startNode(node_type);
    if (depth == 0 && isOtbmRootNodeType(node_type) && !ctx.root_version_parsed) {
        uint32_t raw_version = 0;
        uint16_t width = 0, height = 0;
        uint32_t items_major = 0, items_minor = 0;
        if (node->getU32(raw_version)) {
            ctx.otbm_version = raw_version;
            ctx.root_version_parsed = true;
            ctx.header_facts.otbm_version = Domain::otbmVersionFromRaw(raw_version);
            ctx.header_facts.has_parsed_header = true;
            writer.writeU32(raw_version);
            if (node->getU16(width) && node->getU16(height) &&
                node->getU32(items_major) && node->getU32(items_minor)) {
                ctx.header_facts.items_major = items_major;
                ctx.header_facts.items_minor = items_minor;
                writer.writeU16(width);
                writer.writeU16(height);
                writer.writeU32(items_major);
                writer.writeU32(items_minor);
            }
            refreshInferredRules(ctx);
        }
        copyRemaining(node, writer);
    } else if (depth == 1 && node_type == static_cast<uint8_t>(OtbmNode::MapData)) {
        std::string md_bytes;
        if (const size_t rem = node->bytesRemaining(); rem > 0) {
            if (node->getRAW(md_bytes, rem)) {
                inspectMapDataHeaderAttrs(md_bytes, ctx);
                refreshInferredRules(ctx);
                writer.writeRAW(md_bytes);
            }
        }
    } else if (node_type == static_cast<uint8_t>(OtbmNode::TileArea)) {
        uint16_t bx = 0, by = 0;
        uint8_t bz = 0;
        if (node->getU16(bx) && node->getU16(by) && node->getU8(bz)) {
            ctx.current_area_base = Domain::Position(bx, by, static_cast<int16_t>(bz));
            writer.writeU16(bx);
            writer.writeU16(by);
            writer.writeU8(bz);
        }
        copyRemaining(node, writer);
    } else if (node_type == static_cast<uint8_t>(OtbmNode::Item)) {
        processItemNode(node, writer, ctx);
    } else if (node_type == static_cast<uint8_t>(OtbmNode::Tile) ||
               node_type == static_cast<uint8_t>(OtbmNode::HouseTile)) {
        processTileNode(node, node_type, writer, ctx);
    } else {
        copyRemaining(node, writer);
    }

    if (ctx.error.empty()) {
        for (auto& child : node->children()) {
            processNode(&child, writer, ctx, depth + 1);
            if (!ctx.error.empty()) break;
        }
    }
    writer.endNode();
}

bool isValidOtbmMagic(std::string_view magic) noexcept {
    constexpr char kZero[4] = {0, 0, 0, 0};
    return magic.size() == 4 && (magic == "OTBM" || std::memcmp(magic.data(), kZero, 4) == 0);
}

} // anonymous namespace

OtbmConvertResult OtbmIdConverter::convert(
    const std::filesystem::path& input_path, const std::filesystem::path& output_path,
    ConversionDirection direction, const Domain::ItemDefinitionStore* client_data,
    const ZoneCodecRegistry* zone_codecs,
    const std::optional<Domain::EffectiveFormatRules>& rules) {
    OtbmConvertResult result;
    if (!client_data) {
        result.error = "Client data required for conversion";
        return result;
    }

    std::optional<ZoneCodecRegistry> default_codecs;
    const ZoneCodecRegistry& effective_codecs =
        resolveZoneCodecRegistry(zone_codecs, default_codecs);

    const bool is_gzip = GzipCodec::isGzipFile(input_path);
    std::vector<uint8_t> decompressed_input;
    std::unique_ptr<NodeFileReadHandle> reader;
    std::string magic(4, '\0');
    const std::vector<std::string> accepted{"OTBM", std::string(4, '\0')};

    if (is_gzip) {
        std::string gz_err;
        if (!GzipCodec::decompressFile(input_path, decompressed_input, gz_err)) {
            result.error = gz_err;
            return result;
        }
        if (decompressed_input.size() < 4) {
            result.error = "Compressed OTBM input is shorter than 4-byte header";
            return result;
        }
        std::memcpy(magic.data(), decompressed_input.data(), 4);
        if (!isValidOtbmMagic(magic)) {
            result.error = "Unrecognized OTBM file magic header";
            return result;
        }
        auto mem = std::make_unique<MemoryNodeFileReadHandle>(decompressed_input, accepted);
        if (!mem->isOk()) {
            result.error = "Failed to open decompressed input: " + mem->getErrorMessage();
            return result;
        }
        reader = std::move(mem);
    } else {
        std::ifstream magic_in(input_path, std::ios::binary);
        if (!magic_in.is_open() || !magic_in.read(magic.data(), 4) || !isValidOtbmMagic(magic)) {
            result.error = "Failed to read valid OTBM magic header from '" + fromUtf8Path(input_path) + "'";
            return result;
        }
        magic_in.close();
        auto disk = std::make_unique<DiskNodeFileReadHandle>(input_path, accepted);
        if (!disk->isOk()) {
            result.error = "Failed to open input file: " + disk->getErrorMessage();
            return result;
        }
        reader = std::move(disk);
    }

    BinaryNode* root = reader->getRootNode();
    if (!root) {
        result.error = "Failed to read root node";
        return result;
    }

    NodeFileWriteHandle writer(output_path, magic, is_gzip);
    if (!writer.isOk()) {
        result.error = writer.getError().empty() ? "Failed to open output file for writing" : writer.getError();
        return result;
    }

    ConvertContext ctx;
    ctx.direction = direction;
    ctx.client_data = client_data;
    ctx.zone_codecs = &effective_codecs;
    ctx.header_facts.is_compressed = is_gzip;
    if (rules.has_value()) {
        ctx.rules = *rules;
        ctx.has_explicit_rules = true;
    }
    if (direction == ConversionDirection::ClientToServer) {
        Core::FlatHashMap<uint32_t, uint32_t> seen_server_for_client;
        for (const auto& it : client_data->getItemTypes()) {
            if (it.client_id == 0u || it.server_id == 0u) {
                continue;
            }
            auto [slot, inserted] = seen_server_for_client.tryEmplace(it.client_id, it.server_id);
            if (!inserted && *slot != it.server_id) {
                ctx.ambiguous_client_ids.insert(it.client_id);
            }
        }
    }

    processNode(root, writer, ctx, 0);
    writer.close();

    result.items_converted = ctx.items_converted;
    result.items_skipped = ctx.items_skipped;
    result.ambiguous_client_to_server_count = ctx.ambiguous_client_to_server_count;
    result.warnings = std::move(ctx.warnings);
    if (result.ambiguous_client_to_server_count > 0) {
        result.warnings.push_back(
            std::to_string(result.ambiguous_client_to_server_count) +
            " item(s) mapped from client IDs shared by multiple server IDs (first-wins resolution).");
    }

    auto cleanupTruncatedOutput = [&]() {
        if (output_path != input_path) {
            std::error_code ec;
            std::filesystem::remove(output_path, ec);
        }
    };

    if (!ctx.error.empty()) {
        cleanupTruncatedOutput();
        result.error = std::move(ctx.error);
        return result;
    }
    // Verify reader health after traversal so truncated inputs never succeed silently.
    if (!reader->isOk()) {
        cleanupTruncatedOutput();
        const std::string detail = reader->getErrorMessage();
        result.error = detail.empty()
                           ? "Truncated or malformed OTBM input stream"
                           : ("Input OTBM read error: " + detail);
        return result;
    }
    if (!writer.isOk()) {
        cleanupTruncatedOutput();
        result.error = writer.getError().empty() ? "Error writing output file" : writer.getError();
        return result;
    }

    result.success = true;
    spdlog::info("OTBM ID conversion complete: {} items converted, {} skipped, {} ambiguous",
                 result.items_converted, result.items_skipped,
                 result.ambiguous_client_to_server_count);
    return result;
}

} // namespace MapEditor::IO
