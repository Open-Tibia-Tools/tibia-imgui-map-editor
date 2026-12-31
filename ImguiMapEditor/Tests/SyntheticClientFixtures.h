#pragma once

#include "Utils/PathUtf8.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace MapEditor::TestSupport {

constexpr uint32_t kSyntheticDatSig = 0x12345678u;
constexpr uint32_t kSyntheticSprSig = 0x87654321u;

inline void writeTestFile(const std::filesystem::path &path,
                          std::string_view data) {
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out.is_open()) {
    throw std::runtime_error("Failed to open file for writing: " +
                             Utils::fromUtf8Path(path));
  }
  out.write(data.data(), static_cast<std::streamsize>(data.size()));
  out.close();
  if (!out.good()) {
    throw std::runtime_error("Failed writing file: " +
                             Utils::fromUtf8Path(path));
  }
}

/**
 * Writes minimal Format1057 Tibia.dat + extended Tibia.spr for items 100..max_id.
 * Item 100 is always GROUND; item 101 is GROUND when `item101_is_ground` is true.
 */
inline void writeMinimalDatAndSpr(const std::filesystem::path &client_dir,
                                  uint16_t max_item_id = 102u,
                                  bool item101_is_ground = false) {
  auto appendU16 = [](std::vector<uint8_t> &b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
  };
  auto appendU32 = [](std::vector<uint8_t> &b, uint32_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 16u) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 24u) & 0xFFu));
  };

  std::vector<uint8_t> dat;
  appendU32(dat, kSyntheticDatSig);
  appendU16(dat, max_item_id);
  appendU16(dat, 0u);
  appendU16(dat, 0u);
  appendU16(dat, 0u);
  for (uint16_t id = 100u; id <= max_item_id; ++id) {
    if (id == 100u || (item101_is_ground && id == 101u)) {
      dat.push_back(0x00u); // GROUND
      appendU16(dat, 100u);
    }
    dat.push_back(0xFFu); // End of flags
    dat.push_back(1u);    // width
    dat.push_back(1u);    // height
    dat.push_back(1u);    // layers
    dat.push_back(1u);    // pattern_x
    dat.push_back(1u);    // pattern_y
    dat.push_back(1u);    // pattern_z
    dat.push_back(1u);    // frames
    appendU32(dat, static_cast<uint32_t>(id - 99u));
  }
  writeTestFile(client_dir / "Tibia.dat",
                std::string_view(reinterpret_cast<const char *>(dat.data()),
                                 dat.size()));

  const uint32_t sprite_count =
      static_cast<uint32_t>(max_item_id >= 100u ? (max_item_id - 99u) : 1u);
  std::vector<uint8_t> spr;
  appendU32(spr, kSyntheticSprSig);
  appendU32(spr, sprite_count);
  for (uint32_t i = 0u; i < sprite_count; ++i) {
    appendU32(spr, 0u);
  }
  writeTestFile(client_dir / "Tibia.spr",
                std::string_view(reinterpret_cast<const char *>(spr.data()),
                                 spr.size()));
}

inline void writeMinimalDatSprAndOtb(const std::filesystem::path &client_dir) {
  writeMinimalDatAndSpr(client_dir, 103u, /*item101_is_ground=*/true);

  auto appendEsc = [](std::vector<uint8_t> &b, uint8_t v) {
    if (v == 0xFDu || v == 0xFEu || v == 0xFFu) {
      b.push_back(0xFDu);
    }
    b.push_back(v);
  };
  auto appendEscU16 = [&](std::vector<uint8_t> &b, uint16_t v) {
    appendEsc(b, static_cast<uint8_t>(v & 0xFFu));
    appendEsc(b, static_cast<uint8_t>((v >> 8u) & 0xFFu));
  };
  auto appendEscU32 = [&](std::vector<uint8_t> &b, uint32_t v) {
    appendEsc(b, static_cast<uint8_t>(v & 0xFFu));
    appendEsc(b, static_cast<uint8_t>((v >> 8u) & 0xFFu));
    appendEsc(b, static_cast<uint8_t>((v >> 16u) & 0xFFu));
    appendEsc(b, static_cast<uint8_t>((v >> 24u) & 0xFFu));
  };

  std::vector<uint8_t> otb{'O', 'T', 'B', 'I'};
  otb.push_back(0xFEu);
  appendEsc(otb, 0x00u);
  appendEscU32(otb, 0u);
  appendEsc(otb, 0x01u); // ROOT_ATTR_VERSION
  appendEscU16(otb, 12u);
  appendEscU32(otb, 3u);  // major
  appendEscU32(otb, 57u); // minor
  appendEscU32(otb, 1u);  // build
  for (uint16_t id = 100u; id <= 103u; ++id) {
    otb.push_back(0xFEu);
    appendEsc(otb, (id == 100u || id == 101u) ? 1u : 0u);
    appendEscU32(otb, 0u);
    appendEsc(otb, 0x10u); // ServerId
    appendEscU16(otb, 2u);
    appendEscU16(otb, id);
    appendEsc(otb, 0x11u); // ClientId
    appendEscU16(otb, 2u);
    appendEscU16(otb, id);
    otb.push_back(0xFFu);
  }
  otb.push_back(0xFFu);
  writeTestFile(client_dir / "items.otb",
                std::string_view(reinterpret_cast<const char *>(otb.data()),
                                 otb.size()));
}

} // namespace MapEditor::TestSupport
