#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmReader.h"
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace OtbmParityTest {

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

inline std::vector<uint8_t> readBytes(const fs::path &p) {
  std::ifstream f(p, std::ios::binary);
  require(f.is_open(), "Failed to open for read: " + p.string());
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(f),
                              std::istreambuf_iterator<char>());
}

inline void writeBytes(const fs::path &p, const std::vector<uint8_t> &bytes) {
  fs::create_directories(p.parent_path());
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  require(f.is_open(), "Failed to open for write: " + p.string());
  if (!bytes.empty()) {
    f.write(reinterpret_cast<const char *>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
  }
  require(f.good(), "Write failed: " + p.string());
}

inline void writeText(const fs::path &p, const std::string &text) {
  writeBytes(p, std::vector<uint8_t>(text.begin(), text.end()));
}

inline size_t countSubseq(const std::vector<uint8_t> &hay,
                          const std::vector<uint8_t> &needle) {
  if (needle.empty() || hay.size() < needle.size()) {
    return 0;
  }
  size_t count = 0;
  for (size_t i = 0; i + needle.size() <= hay.size(); ++i) {
    if (std::memcmp(hay.data() + i, needle.data(), needle.size()) == 0) {
      ++count;
    }
  }
  return count;
}

inline bool containsSubseq(const std::vector<uint8_t> &hay,
                           const std::vector<uint8_t> &needle) {
  return countSubseq(hay, needle) > 0;
}

inline std::vector<uint8_t> encodeStringAttr(const std::string &s) {
  std::vector<uint8_t> out;
  const uint16_t len = static_cast<uint16_t>(s.size());
  out.push_back(static_cast<uint8_t>(len & 0xFF));
  out.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
  out.insert(out.end(), s.begin(), s.end());
  return out;
}

inline void appendDoubleBytes(std::vector<uint8_t> &out, double d) {
  const size_t off = out.size();
  out.resize(off + sizeof(double));
  std::memcpy(out.data() + off, &d, sizeof(double));
}

inline void writeHeader(NodeFileWriteHandle &w, OtbmVersion ver,
                        uint32_t major = 3, uint32_t minor = 57) {
  w.startNode(static_cast<uint8_t>(OtbmNode::RootHeader));
  w.writeU32(static_cast<uint32_t>(ver));
  w.writeU16(256);
  w.writeU16(256);
  w.writeU32(major);
  w.writeU32(minor);
  w.startNode(static_cast<uint8_t>(OtbmNode::MapData));
}

inline void writeFooter(NodeFileWriteHandle &w) {
  w.endNode();
  w.endNode();
  w.close();
  require(w.isOk(), "NodeFileWriteHandle close failed: " + w.getError());
}

inline ItemDefinitionStore makeParityStore() {
  ItemDefinitionStore store;
  auto mk = [](uint32_t sid, uint32_t cid, ItemGroup grp,
               ItemFlag flags = ItemFlag::None, const char *name = "") {
    ItemType it;
    it.server_id = sid;
    it.client_id = cid;
    it.group = grp;
    it.flags = flags;
    it.name = name;
    return it;
  };
  store.setItems({
      mk(100, 1000, ItemGroup::Ground, ItemFlag::FullTile, "grass"),
      mk(200, 2000, ItemGroup::None, ItemFlag::None, "sign"),
      mk(201, 2001, ItemGroup::None, ItemFlag::None, "rune_nonstack"),
      mk(202, 2002, ItemGroup::None, ItemFlag::Stackable, "coin_stack"),
      mk(203, 2003, ItemGroup::Podium, ItemFlag::None, "podium"),
      mk(204, 2004, ItemGroup::None, ItemFlag::Unpassable, "wall_block"),
      mk(300, 70002, ItemGroup::None, ItemFlag::None, "ext_target"),
      mk(70000, 70001, ItemGroup::None, ItemFlag::None, "ext_item"),
  });
  return store;
}

} // namespace OtbmParityTest
