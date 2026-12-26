#pragma once

#include "../Item.h"
#include "../OpaqueTileData.h"
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

namespace MapEditor::Domain::History::Detail {

static_assert(
    std::is_same_v<ExtendedAttributes::AttributeValue,
                   std::variant<std::string, int64_t, float, double, bool>>,
    "TileSnapshot attribute variant tags must match ExtendedAttributes::AttributeValue");

template <typename T>
inline void writeValue(std::vector<uint8_t> &buf, const T &value) {
  const uint8_t *ptr = reinterpret_cast<const uint8_t *>(&value);
  buf.insert(buf.end(), ptr, ptr + sizeof(T));
}

template <typename T> inline T readValue(const uint8_t *&ptr) {
  T value;
  std::memcpy(&value, ptr, sizeof(T));
  ptr += sizeof(T);
  return value;
}

inline void writeString16(std::vector<uint8_t> &buf, const std::string &str) {
  const uint16_t len = static_cast<uint16_t>(str.length());
  writeValue(buf, len);
  buf.insert(buf.end(), str.begin(), str.end());
}

inline std::string readString16(const uint8_t *&ptr) {
  const uint16_t len = readValue<uint16_t>(ptr);
  std::string str(reinterpret_cast<const char *>(ptr), len);
  ptr += len;
  return str;
}

inline void writeString32(std::vector<uint8_t> &buf, const std::string &str) {
  const uint32_t len = static_cast<uint32_t>(str.size());
  writeValue(buf, len);
  buf.insert(buf.end(), str.begin(), str.end());
}

inline std::string readString32(const uint8_t *&ptr) {
  const uint32_t len = readValue<uint32_t>(ptr);
  std::string str(reinterpret_cast<const char *>(ptr), len);
  ptr += len;
  return str;
}

inline void writeBytes(std::vector<uint8_t> &buf,
                       const std::vector<uint8_t> &bytes) {
  const uint32_t len = static_cast<uint32_t>(bytes.size());
  writeValue(buf, len);
  if (len > 0) {
    buf.insert(buf.end(), bytes.begin(), bytes.end());
  }
}

inline std::vector<uint8_t> readBytes(const uint8_t *&ptr) {
  const uint32_t len = readValue<uint32_t>(ptr);
  std::vector<uint8_t> bytes;
  if (len > 0) {
    bytes.assign(ptr, ptr + len);
    ptr += len;
  }
  return bytes;
}

inline void writeOpaqueAttributes(std::vector<uint8_t> &buf,
                                  const std::vector<OpaqueTileAttribute> &attrs) {
  writeValue(buf, static_cast<uint32_t>(attrs.size()));
  for (const auto &attr : attrs) {
    writeValue(buf, attr.attributeId);
    writeBytes(buf, attr.rawBytes);
  }
}

inline std::vector<OpaqueTileAttribute>
readOpaqueAttributes(const uint8_t *&ptr) {
  const uint32_t count = readValue<uint32_t>(ptr);
  std::vector<OpaqueTileAttribute> attrs;
  attrs.reserve(count);
  for (uint32_t i = 0; i < count; ++i) {
    OpaqueTileAttribute attr;
    attr.attributeId = readValue<uint8_t>(ptr);
    attr.rawBytes = readBytes(ptr);
    attrs.push_back(std::move(attr));
  }
  return attrs;
}

inline void writeOpaqueNode(std::vector<uint8_t> &buf,
                            const OpaqueChildNode &node) {
  writeValue(buf, node.nodeType);
  writeBytes(buf, node.rawBytes);
  writeValue(buf, static_cast<uint32_t>(node.children.size()));
  for (const auto &child : node.children) {
    writeOpaqueNode(buf, child);
  }
}

inline OpaqueChildNode readOpaqueNode(const uint8_t *&ptr) {
  OpaqueChildNode node;
  node.nodeType = readValue<uint8_t>(ptr);
  node.rawBytes = readBytes(ptr);
  const uint32_t child_count = readValue<uint32_t>(ptr);
  node.children.reserve(child_count);
  for (uint32_t i = 0; i < child_count; ++i) {
    node.children.push_back(readOpaqueNode(ptr));
  }
  return node;
}

inline void writeGenericAttributes(
    std::vector<uint8_t> &buf,
    const ExtendedAttributes::GenericAttributeMap &attrs) {
  writeValue(buf, static_cast<uint32_t>(attrs.size()));
  for (const auto &[key, value] : attrs) {
    writeString32(buf, key);
    writeValue(buf, static_cast<uint8_t>(value.index()));
    if (const auto *s = std::get_if<std::string>(&value)) {
      writeString32(buf, *s);
    } else if (const auto *i = std::get_if<int64_t>(&value)) {
      writeValue(buf, *i);
    } else if (const auto *f = std::get_if<float>(&value)) {
      writeValue(buf, *f);
    } else if (const auto *d = std::get_if<double>(&value)) {
      writeValue(buf, *d);
    } else if (const auto *b = std::get_if<bool>(&value)) {
      writeValue(buf, static_cast<uint8_t>(*b ? 1 : 0));
    }
  }
}

inline void readGenericAttributes(const uint8_t *&ptr, Item &item) {
  const uint32_t count = readValue<uint32_t>(ptr);
  for (uint32_t i = 0; i < count; ++i) {
    std::string key = readString32(ptr);
    const uint8_t tag = readValue<uint8_t>(ptr);
    switch (tag) {
    case 0:
      item.setGenericAttribute(key, readString32(ptr));
      break;
    case 1:
      item.setGenericAttribute(key, readValue<int64_t>(ptr));
      break;
    case 2:
      item.setGenericAttribute(key, readValue<float>(ptr));
      break;
    case 3:
      item.setGenericAttribute(key, readValue<double>(ptr));
      break;
    case 4:
      item.setGenericAttribute(key, readValue<uint8_t>(ptr) != 0);
      break;
    default:
      break;
    }
  }
}

inline void writeItemOpaqueAndInvalid(std::vector<uint8_t> &buf,
                                      const Item *item) {
  uint8_t subflags = 0;
  const bool has_opaque = item->hasOpaqueAttributes();
  const InvalidOtbmItemData *invalid = item->getInvalidOtbmData();
  if (has_opaque) subflags |= 0x01;
  if (invalid) subflags |= 0x02;
  writeValue(buf, subflags);
  if (has_opaque) {
    writeOpaqueAttributes(buf, item->getOpaqueAttributes());
  }
  if (invalid) {
    writeValue(buf, static_cast<uint8_t>(invalid->kind));
    writeBytes(buf, invalid->rawInlineBytes);
    const bool has_node = invalid->rawNode.has_value();
    writeValue(buf, static_cast<uint8_t>(has_node ? 1 : 0));
    if (has_node) {
      writeOpaqueNode(buf, *invalid->rawNode);
    }
  }
}

inline void readItemOpaqueAndInvalid(const uint8_t *&ptr, Item &item) {
  const uint8_t subflags = readValue<uint8_t>(ptr);
  if (subflags & 0x01) {
    auto attrs = readOpaqueAttributes(ptr);
    for (auto &attr : attrs) {
      item.addOpaqueAttribute(std::move(attr));
    }
  }
  if (subflags & 0x02) {
    InvalidOtbmItemData invalid;
    invalid.kind = static_cast<InvalidOtbmItemKind>(readValue<uint8_t>(ptr));
    invalid.rawInlineBytes = readBytes(ptr);
    if (readValue<uint8_t>(ptr) != 0) {
      invalid.rawNode = readOpaqueNode(ptr);
    }
    item.setInvalidOtbmData(std::move(invalid));
  }
}

inline void writeInvalidZoneState(std::vector<uint8_t> &buf,
                                  const InvalidZoneState &state) {
  writeValue(buf, state.rawMapFlags);
  writeValue(buf, state.unknownMapFlags);
  writeValue(buf, static_cast<uint8_t>(state.hasStructuralMismatch ? 1 : 0));
  writeOpaqueAttributes(buf, state.opaqueAttributes);
  writeValue(buf, static_cast<uint32_t>(state.opaqueChildNodes.size()));
  for (const auto &node : state.opaqueChildNodes) {
    writeOpaqueNode(buf, node);
  }
}

inline std::unique_ptr<InvalidZoneState>
readInvalidZoneState(const uint8_t *&ptr) {
  auto state = std::make_unique<InvalidZoneState>();
  state->rawMapFlags = readValue<uint32_t>(ptr);
  state->unknownMapFlags = readValue<uint32_t>(ptr);
  state->hasStructuralMismatch = readValue<uint8_t>(ptr) != 0;
  state->opaqueAttributes = readOpaqueAttributes(ptr);
  const uint32_t node_count = readValue<uint32_t>(ptr);
  state->opaqueChildNodes.reserve(node_count);
  for (uint32_t i = 0; i < node_count; ++i) {
    state->opaqueChildNodes.push_back(readOpaqueNode(ptr));
  }
  return state;
}

} // namespace MapEditor::Domain::History::Detail
