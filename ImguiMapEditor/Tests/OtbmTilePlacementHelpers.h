#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmReader.h"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace OtbmPlacementTest {

namespace fs = std::filesystem;
using MapEditor::Domain::ItemDefinitionStore;
using MapEditor::Domain::ItemFlag;
using MapEditor::Domain::ItemGroup;
using MapEditor::Domain::ItemType;
using MapEditor::IO::NodeFileWriteHandle;
using MapEditor::IO::OtbmAttribute;
using MapEditor::IO::OtbmNode;
using MapEditor::IO::OtbmVersion;

inline void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

struct TempDirGuard {
  fs::path path;
  explicit TempDirGuard(const char *name)
      : path(fs::temp_directory_path() / name) {
    std::error_code ec;
    fs::remove_all(path, ec);
    fs::create_directories(path);
  }
  ~TempDirGuard() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

inline std::vector<uint8_t> readFileBytes(const fs::path &p) {
  std::ifstream f(p, std::ios::binary);
  require(f.is_open(), "Failed to read file: " + p.string());
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(f),
                              std::istreambuf_iterator<char>());
}

inline void writeMinimalHeader(NodeFileWriteHandle &w, OtbmVersion version,
                               uint16_t width = 256, uint16_t height = 256,
                               uint32_t major = 3, uint32_t minor = 57) {
  w.startNode(static_cast<uint8_t>(OtbmNode::RootHeader));
  w.writeU32(static_cast<uint32_t>(version));
  w.writeU16(width);
  w.writeU16(height);
  w.writeU32(major);
  w.writeU32(minor);
  w.startNode(static_cast<uint8_t>(OtbmNode::MapData));
}

inline void writeMinimalFooter(NodeFileWriteHandle &w) {
  w.endNode(); // MapData
  w.endNode(); // RootHeader
  w.close();
  require(w.isOk(), "NodeFileWriteHandle close failed: " + w.getError());
}

inline void startTileArea(NodeFileWriteHandle &w, uint16_t bx, uint16_t by,
                          uint8_t bz) {
  w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
  w.writeU16(bx);
  w.writeU16(by);
  w.writeU8(bz);
}

inline ItemDefinitionStore makePlacementStore() {
  ItemDefinitionStore store;

  auto mk = [](uint32_t sid, uint32_t cid, ItemGroup grp,
               ItemFlag flags = ItemFlag::None, bool is_border = false,
               uint16_t base_ground = 0, const char *name = "") {
    ItemType it;
    it.server_id = sid;
    it.client_id = cid;
    it.group = grp;
    it.flags = is_border ? (flags | ItemFlag::AlwaysOnBottom) : flags;
    it.always_on_top_order = is_border ? 1 : 0;
    it.border_base_ground_id = base_ground;
    it.name = name;
    return it;
  };

  store.setItems({
      mk(101, 101, ItemGroup::Ground, ItemFlag::FullTile, false, 0, "earth"),
      mk(357, 357, ItemGroup::Ground, ItemFlag::FullTile, true, 101, "earth_b1"),
      mk(364, 364, ItemGroup::Ground, ItemFlag::FullTile, true, 101, "earth_b2"),
      mk(4526, 4526, ItemGroup::Ground, ItemFlag::FullTile, false, 0, "grass"),
      mk(3140, 3140, ItemGroup::Ground, ItemFlag::FullTile, true, 0, "void_border"),
      mk(1571, 2210, ItemGroup::None, ItemFlag::Unpassable, false, 0, "rail_h"),
      mk(1573, 2212, ItemGroup::None, ItemFlag::Unpassable, false, 0, "rail_v"),
      mk(2001, 2001, ItemGroup::None, ItemFlag::None, false, 0, "cup"),
      mk(2148, 2148, ItemGroup::None, ItemFlag::Stackable, false, 0, "coin"),
      mk(2006, 2006, ItemGroup::Fluid, ItemFlag::None, false, 0, "vial"),
      mk(70000, 70000, ItemGroup::Ground, ItemFlag::FullTile, false, 0, "ext_ground"),
  });
  // Confirm setBorderBaseGroundId helper works alongside direct initialization
  store.setBorderBaseGroundId(357, 101);
  store.setBorderBaseGroundId(364, 101);
  store.setBorderBaseGroundId(1571, 101); // non-ground must be ignored
  return store;
}

inline size_t countSubsequence(const std::vector<uint8_t> &haystack,
                               const std::vector<uint8_t> &needle) {
  if (needle.empty() || haystack.size() < needle.size()) {
    return 0;
  }
  size_t count = 0;
  for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
    bool match = true;
    for (size_t j = 0; j < needle.size(); ++j) {
      if (haystack[i + j] != needle[j]) {
        match = false;
        break;
      }
    }
    if (match) {
      ++count;
    }
  }
  return count;
}

inline bool unescapedBytesContain(const std::vector<uint8_t> &raw,
                                  const std::vector<uint8_t> &needle) {
  return countSubsequence(raw, needle) > 0;
}

} // namespace OtbmPlacementTest
