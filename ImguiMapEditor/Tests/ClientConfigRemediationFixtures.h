#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace RemediationTestFixtures {

namespace fs = std::filesystem;

inline void require(bool cond, const std::string& msg) {
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

struct TempDirGuard {
    fs::path path;
    explicit TempDirGuard(const char* name) : path(fs::temp_directory_path() / name) {
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path);
    }
    ~TempDirGuard() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

struct ByteWriter {
    std::vector<uint8_t> data;
    void u8(uint8_t v) { data.push_back(v); }
    void u16(uint16_t v) {
        u8(static_cast<uint8_t>(v & 0xFFu));
        u8(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    }
    void u32(uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            u8(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
        }
    }
    void writeFile(const fs::path& p) const {
        fs::create_directories(p.parent_path());
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        require(f.is_open(), "Failed to create: " + p.string());
        if (!data.empty()) {
            f.write(reinterpret_cast<const char*>(data.data()),
                    static_cast<std::streamsize>(data.size()));
        }
        require(f.good(), "Failed to write: " + p.string());
    }
};

inline void writeTextFile(const fs::path& p, const std::string& text) {
    ByteWriter w;
    w.data.assign(text.begin(), text.end());
    w.writeFile(p);
}

inline std::string readTextFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    require(f.is_open(), "Failed to open: " + p.string());
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

inline void writeGen6Dat(const fs::path& path, uint32_t sig, uint32_t sprite_id,
                         bool empty_outfit_frame_groups = false) {
    ByteWriter w;
    w.u32(sig);
    w.u16(100);
    w.u16(1);
    w.u16(0);
    w.u16(0);
    // Item 100
    w.u8(0x10);
    w.u8(0xFE);
    w.u8(0xFF);
    for (int i = 0; i < 6; ++i) w.u8(1);
    w.u8(2);
    w.u8(1);
    w.u32(2);
    w.u8(0);
    w.u32(100);
    w.u32(150);
    w.u32(100);
    w.u32(150);
    w.u32(sprite_id);
    w.u32(sprite_id + 1u);
    // Outfit 1
    w.u8(0xFF);
    if (empty_outfit_frame_groups) {
        w.u8(0); // group_count = 0 -> exercises 2-pass allow_empty_frame_groups
    } else {
        w.u8(2);
        for (uint8_t gt = 0; gt < 2; ++gt) {
            w.u8(gt);
            for (int i = 0; i < 6; ++i) w.u8(1);
            w.u8(1);
            w.u32(sprite_id);
        }
    }
    w.writeFile(path);
}

inline void writeGen5NonExtendedDat(const fs::path& path, uint32_t sig) {
    ByteWriter w;
    w.u32(sig);
    w.u16(100);
    w.u16(0);
    w.u16(0);
    w.u16(0);
    w.u8(0xFF);
    for (int i = 0; i < 7; ++i) w.u8(1);
    w.u16(1u);
    w.writeFile(path);
}

inline void writeMultiSpriteSpr(const fs::path& path, uint32_t sig, uint32_t count,
                                bool extended, bool with_alpha) {
    ByteWriter w;
    w.u32(sig);
    if (extended) {
        w.u32(count);
    } else {
        w.u16(static_cast<uint16_t>(count));
    }
    const uint32_t header_prefix = extended ? 8u : 6u;
    const uint32_t record_size = 3u + 2u + 4u + (with_alpha ? 4u : 3u);
    const uint32_t data_start = header_prefix + count * 4u;
    for (uint32_t i = 0; i < count; ++i) {
        w.u32(data_start + i * record_size);
    }
    const uint16_t blob_size = static_cast<uint16_t>(4u + (with_alpha ? 4u : 3u));
    for (uint32_t i = 0; i < count; ++i) {
        w.u8(0xFF);
        w.u8(0x00);
        w.u8(0xFF);
        w.u16(blob_size);
        w.u16(10u);
        w.u16(1u);
        w.u8(static_cast<uint8_t>(10 + (i % 200)));
        w.u8(20u);
        w.u8(30u);
        if (with_alpha) {
            w.u8(255u);
        }
    }
    w.writeFile(path);
}

inline void writeMinimalOtb(const fs::path& path, uint32_t major, uint32_t minor,
                            uint16_t server_id = 100, uint16_t client_id = 100) {
    ByteWriter w;
    auto esc = [&](uint8_t b) {
        if (b == 0xFDu || b == 0xFEu || b == 0xFFu) w.u8(0xFDu);
        w.u8(b);
    };
    auto escU16 = [&](uint16_t v) {
        esc(static_cast<uint8_t>(v & 0xFFu));
        esc(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    };
    auto escU32 = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) esc(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
    };

    w.u8('O'); w.u8('T'); w.u8('B'); w.u8('I');
    w.u8(0xFEu); w.u8(0x00u);
    escU32(0u);
    esc(0x01u); escU16(140u);
    escU32(major); escU32(minor); escU32(1u);
    for (int i = 0; i < 128; ++i) esc(0u);

    w.u8(0xFEu); w.u8(0x01u);
    escU32(0u);
    esc(0x10u); escU16(2u); escU16(server_id);
    esc(0x11u); escU16(2u); escU16(client_id);
    w.u8(0xFFu);
    w.u8(0xFFu);
    w.writeFile(path);
}

inline void writeSyntheticProtobufFolder(const fs::path& root) {
    const fs::path assets = root / "assets";
    writeTextFile(assets / "catalog-content.json", R"([
        {"type":"appearances","file":"appearances-1525.dat"},
        {"type":"sprite","file":"sheet0.bmp.lzma","spritetype":0,"firstspriteid":1,"lastspriteid":144,"area":1}
    ])");
    ByteWriter sheet;
    sheet.data = {0x00, 0x70, 0x0A, 0xFA, 0x80, 0x24};
    sheet.writeFile(assets / "sheet0.bmp.lzma");

    struct Pb {
        std::vector<uint8_t> b;
        void varint(uint64_t v) {
            while (v >= 0x80u) { b.push_back(static_cast<uint8_t>((v & 0x7Fu) | 0x80u)); v >>= 7u; }
            b.push_back(static_cast<uint8_t>(v));
        }
        void tagV(uint32_t f, uint64_t v) { varint((uint64_t(f) << 3u) | 0u); varint(v); }
        void tagB(uint32_t f, const std::vector<uint8_t>& x) {
            varint((uint64_t(f) << 3u) | 2u); varint(x.size()); b.insert(b.end(), x.begin(), x.end());
        }
        void tagS(uint32_t f, const std::string& s) {
            varint((uint64_t(f) << 3u) | 2u); varint(s.size()); b.insert(b.end(), s.begin(), s.end());
        }
    };
    Pb si, fg, bank, flags, obj, siO, fgO, outfit, rootPb;
    si.tagV(1, 1); si.tagV(2, 1); si.tagV(3, 1); si.tagV(4, 1); si.tagV(5, 1);
    fg.tagV(1, 2); fg.tagB(3, si.b);
    bank.tagV(1, 120); flags.tagB(1, bank.b);
    obj.tagV(1, 100); obj.tagB(2, fg.b); obj.tagB(3, flags.b); obj.tagS(4, "proto grass");
    siO.tagV(5, 1); fgO.tagV(1, 0); fgO.tagB(3, siO.b);
    outfit.tagV(1, 1); outfit.tagB(2, fgO.b);
    rootPb.tagB(1, obj.b);
    rootPb.tagB(2, outfit.b);

    ByteWriter app;
    app.data = std::move(rootPb.b);
    app.writeFile(assets / "appearances-1525.dat");
}

} // namespace RemediationTestFixtures
