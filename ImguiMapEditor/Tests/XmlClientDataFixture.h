#pragma once

#include "Domain/ClientVersion.h"
#include "Services/ClientDataService.h"
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace TestHarness {

struct SyntheticOtbEntry {
  uint16_t server_id = 100;
  uint16_t client_id = 100;
  uint8_t group = 0;
};

struct SyntheticDatEntry {
  uint16_t minimap_color = 0;
  uint32_t sprite_id = 1;
};

inline void writeSyntheticClientDataFiles(
    const std::filesystem::path &dir,
    const std::vector<SyntheticOtbEntry> &otbEntries,
    const std::vector<SyntheticDatEntry> &datEntries,
    MapEditor::Domain::ClientVersion &outVersion,
    std::filesystem::path &outOtbPath) {
  std::filesystem::create_directories(dir);

  // 1) Minimal OTB file
  std::vector<uint8_t> otb;
  auto pushEscaped = [&](uint8_t b) {
    if (b == 0xFDu || b == 0xFEu || b == 0xFFu) {
      otb.push_back(0xFDu);
    }
    otb.push_back(b);
  };
  auto pushU16 = [&](uint16_t v) {
    pushEscaped(static_cast<uint8_t>(v & 0xFFu));
    pushEscaped(static_cast<uint8_t>((v >> 8u) & 0xFFu));
  };
  auto pushU32 = [&](uint32_t v) {
    for (int i = 0; i < 4; ++i) {
      pushEscaped(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
    }
  };
  auto pushAttrU16 = [&](uint8_t attr, uint16_t v) {
    pushEscaped(attr);
    pushU16(2u);
    pushU16(v);
  };

  otb.insert(otb.end(), {'O', 'T', 'B', 'I'});
  otb.push_back(0xFEu);
  otb.push_back(0x00u); // Root node
  pushU32(0u);          // Root flags
  pushEscaped(0x01u);   // Root version attr
  pushU16(140u);
  pushU32(3u);
  pushU32(57u);
  pushU32(1u);
  for (int i = 0; i < 128; ++i) {
    pushEscaped(0u);
  }
  for (const auto &entry : otbEntries) {
    otb.push_back(0xFEu);
    otb.push_back(entry.group);
    pushU32(0u);
    pushAttrU16(0x10u, entry.server_id);
    pushAttrU16(0x11u, entry.client_id);
    otb.push_back(0xFFu);
  }
  otb.push_back(0xFFu); // End root

  outOtbPath = dir / "items.otb";
  {
    std::ofstream f(outOtbPath, std::ios::binary | std::ios::trunc);
    if (!f) {
      throw std::runtime_error("Failed to write synthetic items.otb");
    }
    f.write(reinterpret_cast<const char *>(otb.data()),
            static_cast<std::streamsize>(otb.size()));
  }

  // 2) Minimal Gen6 (v1098) Tibia.dat for client IDs 100..(100 + datEntries.size() - 1)
  std::vector<uint8_t> dat;
  auto datU8 = [&](uint8_t v) { dat.push_back(v); };
  auto datU16 = [&](uint16_t v) {
    dat.push_back(static_cast<uint8_t>(v & 0xFFu));
    dat.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
  };
  auto datU32 = [&](uint32_t v) {
    for (int i = 0; i < 4; ++i) {
      dat.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
    }
  };
  constexpr uint32_t kSig = 0x1098CAFEu;
  const uint16_t maxClientId =
      static_cast<uint16_t>(99u + datEntries.size());
  datU32(kSig);
  datU16(maxClientId);
  datU16(0u);
  datU16(0u);
  datU16(0u);
  for (const auto &de : datEntries) {
    if (de.minimap_color != 0) {
      // Gen6 canonical flag 0x1D = MinimapColor (u16)
      datU8(0x1Du);
      datU16(de.minimap_color);
    }
    datU8(0xFFu); // End flags
    // Texture group: w=1, h=1, layers=1, px=1, py=1, pz=1, frames=1, u32 sprite
    datU8(1u);
    datU8(1u);
    datU8(1u);
    datU8(1u);
    datU8(1u);
    datU8(1u);
    datU8(1u);
    datU32(de.sprite_id);
  }
  const auto datPath = dir / "Tibia.dat";
  {
    std::ofstream f(datPath, std::ios::binary | std::ios::trunc);
    if (!f) {
      throw std::runtime_error("Failed to write synthetic Tibia.dat");
    }
    f.write(reinterpret_cast<const char *>(dat.data()),
            static_cast<std::streamsize>(dat.size()));
  }

  // 3) Minimal extended Tibia.spr (1 empty sprite slot)
  std::vector<uint8_t> spr;
  auto sprU32 = [&](uint32_t v) {
    for (int i = 0; i < 4; ++i) {
      spr.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
    }
  };
  sprU32(kSig);
  sprU32(1u);
  sprU32(0u);
  const auto sprPath = dir / "Tibia.spr";
  {
    std::ofstream f(sprPath, std::ios::binary | std::ios::trunc);
    if (!f) {
      throw std::runtime_error("Failed to write synthetic Tibia.spr");
    }
    f.write(reinterpret_cast<const char *>(spr.data()),
            static_cast<std::streamsize>(spr.size()));
  }

  outVersion = MapEditor::Domain::ClientVersion();
  outVersion.setVersion(1098);
  outVersion.setClientPath(dir);
  outVersion.setMetadataFile("Tibia.dat");
  outVersion.setSpritesFile("Tibia.spr");
  outVersion.setDatFormat(MapEditor::Domain::DatFormat::Format1057);
  outVersion.setDatSignature(kSig);
  outVersion.setSprSignature(kSig);
  outVersion.setExtended(true);
  outVersion.setFrameDurations(false);
  outVersion.setFrameGroups(false);
}

} // namespace TestHarness
