#include "OtbmIdConverter.h"
#include "OtbmReader.h"
#include "../Compression/GzipCodec.h"
#include "../NodeFileReader.h"
#include "../NodeFileWriter.h"
#include "Domain/ItemDefinitionStore.h"
#include <spdlog/spdlog.h>
#include <cstring>
#include <fstream>
#include <memory>
#include <string_view>
#include <vector>

namespace MapEditor::IO {

namespace {

// Helper to convert a single ID
uint32_t convertId(uint32_t id, ConversionDirection direction, 
                   const Domain::ItemDefinitionStore* client_data,
                   size_t& converted, size_t& skipped) {
    if (id == 0 || !client_data) {
        return id;
    }
    
    if (direction == ConversionDirection::ServerToClient) {
        const auto* type = client_data->getItemTypeByServerId(id);
        if (type && type->client_id > 0) {
            converted++;
            return type->client_id;
        }
    } else {
        const auto* type = client_data->getItemTypeByClientId(id);
        if (type && type->server_id > 0) {
            converted++;
            return type->server_id;
        }
    }
    
    skipped++;
    return id;
}

struct AttrMapEntry {
    std::string key;
    uint8_t type = 0;
    std::string raw_value;
};

struct ParsedItemAttrs {
    std::string_view prefix;
    std::string_view suffix;
    std::vector<AttrMapEntry> entries;
    bool has_attr_map = false;
};

template <typename T>
bool readPod(std::string_view buf, size_t& offset, T& out) {
    if (offset > buf.size() || sizeof(T) > buf.size() - offset) return false;
    std::memcpy(&out, buf.data() + offset, sizeof(T));
    offset += sizeof(T);
    return true;
}

bool readStr16(std::string_view buf, size_t& offset, std::string* out) {
    uint16_t len = 0;
    if (!readPod(buf, offset, len) || len > buf.size() - offset) return false;
    if (out) out->assign(buf.data() + offset, len);
    offset += len;
    return true;
}

size_t fixedAttrBytes(OtbmAttribute attr) {
    switch (attr) {
        case OtbmAttribute::Count:
        case OtbmAttribute::RuneCharges:
        case OtbmAttribute::HouseDoorId:
        case OtbmAttribute::Tier:
            return 1;
        case OtbmAttribute::Charges:
        case OtbmAttribute::ActionId:
        case OtbmAttribute::UniqueId:
        case OtbmAttribute::DepotId:
            return 2;
        case OtbmAttribute::Duration:
        case OtbmAttribute::DecayingState:
        case OtbmAttribute::WrittenDate:
        case OtbmAttribute::SleeperGuid:
        case OtbmAttribute::SleepStart:
            return 4;
        case OtbmAttribute::TeleportDest:
            return 5;
        case OtbmAttribute::PodiumOutfit:
            return 15;
        default:
            return 0;
    }
}

bool parseAttrMapRaw(std::string_view buf, size_t& offset, std::vector<AttrMapEntry>& entries) {
    uint16_t count = 0;
    if (!readPod(buf, offset, count)) return false;
    entries.clear();
    entries.reserve(count);
    for (uint16_t i = 0; i < count; ++i) {
        AttrMapEntry entry;
        if (!readStr16(buf, offset, &entry.key) || !readPod(buf, offset, entry.type)) return false;
        const size_t val_start = offset;
        if (entry.type == 1) {
            uint32_t len = 0;
            if (!readPod(buf, offset, len) || len > buf.size() - offset) return false;
            offset += len;
        } else {
            const size_t sz = (entry.type == 2 || entry.type == 3) ? 4 : (entry.type == 4 ? 8 : (entry.type == 5 ? 1 : 0));
            if (sz == 0 || sz > buf.size() - offset) return false;
            offset += sz;
        }
        entry.raw_value.assign(buf.data() + val_start, offset - val_start);
        entries.push_back(std::move(entry));
    }
    return true;
}

bool scanItemAttributes(std::string_view raw, ParsedItemAttrs& out) {
    size_t offset = 0;
    while (offset < raw.size()) {
        const size_t attr_start = offset;
        uint8_t raw_attr = 0;
        if (!readPod(raw, offset, raw_attr)) return false;
        const auto attr = static_cast<OtbmAttribute>(raw_attr);
        if (const size_t fixed = fixedAttrBytes(attr); fixed > 0) {
            if (fixed > raw.size() - offset) return false;
            offset += fixed;
        } else if (attr == OtbmAttribute::Text || attr == OtbmAttribute::Desc || attr == OtbmAttribute::WrittenBy) {
            if (!readStr16(raw, offset, nullptr)) return false;
        } else if (attr == OtbmAttribute::AttributeMap) {
            if (!parseAttrMapRaw(raw, offset, out.entries)) return false;
            out.prefix = raw.substr(0, attr_start);
            out.suffix = raw.substr(offset);
            out.has_attr_map = true;
            return true;
        } else {
            out.prefix = raw;
            return true;
        }
    }
    out.prefix = raw;
    return true;
}

void setServerIdEntry(std::vector<AttrMapEntry>& entries, uint32_t id) {
    std::string raw(sizeof(id), '\0');
    std::memcpy(raw.data(), &id, sizeof(id));
    for (auto& entry : entries) {
        if (entry.key == "serverId") {
            entry.type = 2;
            entry.raw_value = std::move(raw);
            return;
        }
    }
    entries.insert(entries.begin(), AttrMapEntry{"serverId", 2, std::move(raw)});
}

void writeParsedItemAttrs(NodeFileWriteHandle& writer, const ParsedItemAttrs& parsed) {
    if (!parsed.prefix.empty()) {
        writer.writeRAW(reinterpret_cast<const uint8_t*>(parsed.prefix.data()), parsed.prefix.size());
    }
    if (!parsed.entries.empty()) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::AttributeMap));
        writer.writeU16(static_cast<uint16_t>(parsed.entries.size()));
        for (const auto& entry : parsed.entries) {
            writer.writeString(entry.key);
            writer.writeU8(entry.type);
            writer.writeRAW(entry.raw_value);
        }
    }
    if (!parsed.suffix.empty()) {
        writer.writeRAW(reinterpret_cast<const uint8_t*>(parsed.suffix.data()), parsed.suffix.size());
    }
}

void processItemNode(BinaryNode* node, NodeFileWriteHandle& writer,
                     ConversionDirection direction, const Domain::ItemDefinitionStore* client_data,
                     size_t& converted, size_t& skipped) {
    uint16_t item_id = 0;
    if (!node->getU16(item_id)) return;

    std::string remaining_data;
    if (const size_t remaining = node->bytesRemaining(); remaining > 0) {
        node->getRAW(remaining_data, remaining);
    }

    if (item_id != 0) {
        const uint32_t new_id = convertId(item_id, direction, client_data, converted, skipped);
        if (new_id <= 0xFFFF) {
            writer.writeU16(static_cast<uint16_t>(new_id));
            if (!remaining_data.empty()) writer.writeRAW(remaining_data);
            return;
        }
        writer.writeU16(0);
        ParsedItemAttrs parsed;
        if (scanItemAttributes(remaining_data, parsed)) {
            setServerIdEntry(parsed.entries, new_id);
            writeParsedItemAttrs(writer, parsed);
        } else if (!remaining_data.empty()) {
            writer.writeRAW(remaining_data);
        }
        return;
    }

    ParsedItemAttrs parsed;
    uint32_t ext_id = 0;
    bool found_ext_id = false;
    if (scanItemAttributes(remaining_data, parsed) && parsed.has_attr_map) {
        for (const auto& entry : parsed.entries) {
            if (entry.key == "serverId" && entry.type == 2 && entry.raw_value.size() == 4) {
                std::memcpy(&ext_id, entry.raw_value.data(), sizeof(ext_id));
                found_ext_id = (ext_id > 0);
                break;
            }
        }
    }

    if (!found_ext_id) {
        writer.writeU16(0);
        if (!remaining_data.empty()) writer.writeRAW(remaining_data);
        return;
    }

    const uint32_t new_id = convertId(ext_id, direction, client_data, converted, skipped);
    if (new_id <= 0xFFFF) {
        writer.writeU16(static_cast<uint16_t>(new_id));
        std::erase_if(parsed.entries, [](const AttrMapEntry& e) { return e.key == "serverId"; });
    } else {
        writer.writeU16(0);
        setServerIdEntry(parsed.entries, new_id);
    }
    writeParsedItemAttrs(writer, parsed);
}

// Recursive node processor that copies nodes while converting item IDs
void processNode(BinaryNode* node, NodeFileWriteHandle& writer, 
                 ConversionDirection direction, const Domain::ItemDefinitionStore* client_data,
                 size_t& converted, size_t& skipped, uint8_t parent_type) {
    
    // Read the node type (first byte after node start)
    uint8_t node_type;
    if (!node->getU8(node_type)) {
        return;
    }
    
    writer.startNode(node_type);
    
    // Handle different node types
    if (node_type == static_cast<uint8_t>(OtbmNode::Item)) {
        processItemNode(node, writer, direction, client_data, converted, skipped);
    } 
    else if (node_type == static_cast<uint8_t>(OtbmNode::Tile) ||
             node_type == static_cast<uint8_t>(OtbmNode::HouseTile)) {
        // Tile nodes have: x_offset, y_offset, [house_id for HouseTile], then attributes
        // We need to parse attributes to find inline items (OtbmAttribute::Item)
        
        uint8_t x_offset, y_offset;
        if (!node->getU8(x_offset) || !node->getU8(y_offset)) {
            writer.endNode();
            return;
        }
        writer.writeU8(x_offset);
        writer.writeU8(y_offset);
        
        if (node_type == static_cast<uint8_t>(OtbmNode::HouseTile)) {
            uint32_t house_id;
            if (node->getU32(house_id)) {
                writer.writeU32(house_id);
            }
        }
        
        std::vector<uint32_t> extended_inline_items;
        uint8_t raw_attr = 0;
        while (node->bytesRemaining() > 0 && node->getU8(raw_attr)) {
            const auto attr = static_cast<OtbmAttribute>(raw_attr);
            if (attr == OtbmAttribute::Item) {
                uint16_t item_id = 0;
                if (node->getU16(item_id)) {
                    const uint32_t new_id = convertId(item_id, direction, client_data, converted, skipped);
                    if (new_id > 0xFFFF) {
                        extended_inline_items.push_back(new_id);
                    } else {
                        writer.writeU8(raw_attr);
                        writer.writeU16(static_cast<uint16_t>(new_id));
                    }
                }
            } else if (attr == OtbmAttribute::TileFlags) {
                writer.writeU8(raw_attr);
                uint32_t flags = 0;
                if (node->getU32(flags)) writer.writeU32(flags);
            } else if (const size_t fixed = fixedAttrBytes(attr); fixed > 0) {
                writer.writeU8(raw_attr);
                std::string data;
                if (node->getRAW(data, fixed)) writer.writeRAW(data);
            } else if (attr == OtbmAttribute::Text || attr == OtbmAttribute::Desc ||
                       attr == OtbmAttribute::Description || attr == OtbmAttribute::ExtFile ||
                       attr == OtbmAttribute::ExtSpawnFile || attr == OtbmAttribute::ExtHouseFile ||
                       attr == OtbmAttribute::ExtSpawnNpcFile || attr == OtbmAttribute::ExtZoneFile ||
                       attr == OtbmAttribute::WrittenBy) {
                writer.writeU8(raw_attr);
                std::string str;
                if (node->getString(str)) writer.writeString(str);
            } else {
                if (attr != OtbmAttribute::AttributeMap) {
                    spdlog::trace("OtbmIdConverter: Unknown tile attribute {} at position, stopping", raw_attr);
                }
                writer.writeU8(raw_attr);
                if (const size_t remaining = node->bytesRemaining(); remaining > 0) {
                    std::string data;
                    if (node->getRAW(data, remaining)) writer.writeRAW(data);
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
            writer.writeU8(2);
            writer.writeU32(ext_id);
            writer.endNode();
        }
    }
    else {
        // All other nodes: copy data as-is
        size_t remaining = node->bytesRemaining();
        if (remaining > 0) {
            std::string data;
            if (node->getRAW(data, remaining)) {
                writer.writeRAW(data);
            }
        }
    }
    
    // Process children recursively
    for (auto& child : node->children()) {
        processNode(&child, writer, direction, client_data, converted, skipped, node_type);
    }
    
    writer.endNode();
}

} // anonymous namespace

OtbmConvertResult OtbmIdConverter::convert(
    const std::filesystem::path& input_path,
    const std::filesystem::path& output_path,
    ConversionDirection direction,
    const Domain::ItemDefinitionStore* client_data
) {
    OtbmConvertResult result;
    
    if (!client_data) {
        result.error = "Client data required for conversion";
        return result;
    }
    
    const bool is_gzip = GzipCodec::isGzipFile(input_path);
    std::vector<uint8_t> decompressed_input;
    std::unique_ptr<NodeFileReadHandle> reader;

    if (is_gzip) {
        std::string gz_err;
        if (!GzipCodec::decompressFile(input_path, decompressed_input, gz_err)) {
            result.error = gz_err;
            return result;
        }
        auto mem = std::make_unique<MemoryNodeFileReadHandle>(
            decompressed_input, std::vector<std::string>{"OTBM", std::string(4, '\0')});
        if (!mem->isOk()) {
            result.error = "Failed to open decompressed input: " + mem->getErrorMessage();
            return result;
        }
        reader = std::move(mem);
    } else {
        auto disk = std::make_unique<DiskNodeFileReadHandle>(
            input_path, std::vector<std::string>{"OTBM", std::string(4, '\0')});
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

    if (is_gzip) {
        NodeFileWriteHandle writer("OTBM");
        if (!writer.isOk()) {
            result.error = "Failed to initialize buffered writer";
            return result;
        }
        processNode(root, writer, direction, client_data,
                    result.items_converted, result.items_skipped, 0);
        writer.close();
        if (!writer.isOk()) {
            result.error = "Error writing converted OTBM data";
            return result;
        }
        const auto buffer = writer.takeBuffer();
        std::string gz_err;
        if (!GzipCodec::compressBufferToFile(output_path, buffer, gz_err)) {
            result.error = gz_err;
            return result;
        }
    } else {
        NodeFileWriteHandle writer(output_path, "OTBM");
        if (!writer.isOk()) {
            result.error = "Failed to open output file for writing";
            return result;
        }
        processNode(root, writer, direction, client_data,
                    result.items_converted, result.items_skipped, 0);
        writer.close();
        if (!writer.isOk()) {
            result.error = "Error writing output file";
            return result;
        }
    }
    
    result.success = true;
    
    spdlog::info("OTBM ID conversion complete: {} items converted, {} skipped",
                result.items_converted, result.items_skipped);
    
    return result;
}

} // namespace MapEditor::IO
