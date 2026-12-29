#include "IO/Compression/GzipCodec.h"
#include "IO/Flags/CanonicalFlags.h"
#include "IO/ISpriteSource.h"
#include "IO/Readers/DatReaderFactory.h"
#include "IO/SprReader.h"
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
#ifndef ZLIB_CONST
#define ZLIB_CONST
#endif
#include <zlib.h>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor::IO;

void require(bool cond, const std::string& msg) {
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
        data.push_back(static_cast<uint8_t>(v & 0xFFu));
        data.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    }
    void s16(int16_t v) { u16(static_cast<uint16_t>(v)); }
    void u32(uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            data.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
        }
    }
    void str16(const std::string& s) {
        u16(static_cast<uint16_t>(s.size()));
        data.insert(data.end(), s.begin(), s.end());
    }
    void writeFile(const fs::path& path) const {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        require(out.is_open(), "Failed to create test binary: " + path.string());
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        require(out.good(), "Failed to write test binary: " + path.string());
    }
};

void writeDatHeader(ByteWriter& w, uint32_t sig, uint16_t items, uint16_t outfits = 0) {
    w.u32(sig);
    w.u16(items);
    w.u16(outfits);
    w.u16(0);
    w.u16(0);
}

void writeTextureGroup(ByteWriter& w, uint8_t width, uint8_t height, uint8_t frames,
                       bool read_pz, bool extended_sprites, bool has_durations,
                       const std::vector<uint32_t>& sprites,
                       const std::vector<std::pair<uint32_t, uint32_t>>& durations = {}) {
    w.u8(width); w.u8(height);
    if (width > 1 || height > 1) w.u8(32);
    w.u8(1); w.u8(1); w.u8(1);
    if (read_pz) w.u8(1);
    w.u8(frames);
    if (frames > 1 && has_durations) {
        w.u8(1); w.u32(2); w.u8(0);
        for (uint8_t f = 0; f < frames; ++f) {
            w.u32(durations[f].first);
            w.u32(durations[f].second);
        }
    }
    for (uint32_t s : sprites) {
        if (extended_sprites) w.u32(s); else w.u16(static_cast<uint16_t>(s));
    }
}

void testGen1V710(const fs::path& dir) {
    ByteWriter w;
    writeDatHeader(w, 0x11112222u, 100);
    w.u8(0x05); w.u8(0x06); w.u8(0x08); w.u16(140); w.u8(0x11); w.u8(0x14); w.u8(0x24); w.u8(0xFF);
    writeTextureGroup(w, 1, 1, 1, false, false, false, {42});
    const fs::path p = dir / "gen1.dat";
    w.writeFile(p);

    const DatResult res = DatReaderFactory::read(p, 710, 0x11112222u);
    require(res.success && res.items.size() == 1, "Gen1 DAT read failed: " + res.error);
    const auto& it = res.items[0];
    require(it.is_useable && it.force_use, "Gen1 MULTI_USE/FORCE_USE mismatch");
    require(!it.is_writable && it.writable_once && it.max_text_length == 140, "Gen1 WRITABLE_ONCE mismatch");
    require(it.floor_change && it.has_offset && it.offset_x == 8 && it.offset_y == 8, "Gen1 offset/floor mismatch");
    require(it.wrappable && it.sprite_ids == std::vector<uint32_t>{42}, "Gen1 sprite/wrappable mismatch");
    require(!DatReaderFactory::read(p, 710, 0xDEADBEEFu).success, "Gen1 expected_signature mismatch should fail");
}

void testGen2V740(const fs::path& dir) {
    ByteWriter w;
    writeDatHeader(w, 0x22223333u, 100);
    w.u8(0x19); w.u8(0x1A); w.u8(0x1B); w.u8(0x1D); w.u16(1100); w.u8(0x14); w.u8(0xFF);
    writeTextureGroup(w, 1, 1, 1, false, false, false, {77});
    const fs::path p = dir / "gen2.dat";
    w.writeFile(p);

    const DatResult res = DatReaderFactory::createForGeneration(2)->read(p);
    require(res.success, "Gen2 DAT read failed: " + res.error);
    const auto& it = res.items[0];
    require(it.is_hangable && it.is_vertical && it.is_horizontal, "Gen2 hang/hook flags mismatch");
    require(it.lens_help == 1100 && it.has_offset && it.offset_x == 8 && it.offset_y == 8, "Gen2 LENS_HELP/offset mismatch");
}

void testGen3V755(const fs::path& dir) {
    ByteWriter w;
    writeDatHeader(w, 0x33334444u, 100);
    w.u8(0x01); w.u8(0x06); w.u8(0x07); w.u8(0x17); w.u8(0x18); w.s16(-12); w.s16(6); w.u8(0xFF);
    writeTextureGroup(w, 1, 1, 1, true, false, false, {88});
    const fs::path p = dir / "gen3.dat";
    w.writeFile(p);

    const DatResult res = DatReaderFactory::read(p, 772);
    require(res.success, "Gen3 DAT read failed: " + res.error);
    const auto& it = res.items[0];
    require(it.is_ground_border && it.is_on_bottom, "Gen3 GROUND_BORDER mismatch");
    require(it.force_use && it.is_useable && it.floor_change, "Gen3 flags mismatch");
    require(it.has_offset && it.offset_x == -12 && it.offset_y == 6, "Gen3 HAS_OFFSET read mismatch");
}

void testGen4V780(const fs::path& dir) {
    ByteWriter w;
    writeDatHeader(w, 0x44445555u, 100);
    w.u8(0x08); w.u8(0x17); w.u8(0x18); w.u8(0x20); w.u8(0x27);
    for (int16_t v = 1; v <= 8; ++v) w.s16(v * 10);
    w.u8(0xFF);
    writeTextureGroup(w, 1, 1, 4, true, false, false, {10, 11, 12, 13});
    const fs::path p = dir / "gen4.dat";
    w.writeFile(p);

    const DatResult res = DatReaderFactory::read(p, 800);
    require(res.success, "Gen4 DAT read failed: " + res.error);
    const auto& it = res.items[0];
    require(it.has_charges && it.dont_hide && it.floor_change && it.ignore_look, "Gen4 flags mismatch");
    require(it.has_bones && it.bones_offset[0] == 10 && it.bones_offset[1] == 20 &&
            it.bones_offset[4] == 30 && it.bones_offset[5] == 40 &&
            it.bones_offset[2] == 50 && it.bones_offset[3] == 60 &&
            it.bones_offset[6] == 70 && it.bones_offset[7] == 80, "Gen4 HAS_BONES mismatch");
    require(it.frames == 4 && !it.has_animation_data && it.frame_durations.empty() &&
            it.total_duration == 0 && it.animation_mode == 1, "Gen4 legacy animation contract mismatch");
}

void testGen5V860(const fs::path& dir) {
    ByteWriter w;
    writeDatHeader(w, 0x55556666u, 100);
    w.u8(0x17); w.u8(0x20); w.u16(4);
    w.u8(0x21); w.u16(20); w.u16(100); w.u16(100); w.str16("knight armor"); w.u16(1); w.u16(35);
    w.u8(0x27); for (int i = 0; i < 8; ++i) w.s16(-5);
    w.u8(0xFF);
    writeTextureGroup(w, 1, 1, 1, true, false, false, {501});
    const fs::path p = dir / "gen5.dat";
    w.writeFile(p);

    const DatResult res = DatReaderFactory::read(p, 860);
    require(res.success, "Gen5 DAT read failed: " + res.error);
    const auto& it = res.items[0];
    require(it.is_translucent && it.is_cloth && it.cloth_slot == 4, "Gen5 TRANSLUCENT/CLOTH mismatch");
    require(it.has_market_data && it.market_name == "knight armor" && it.market_level == 35, "Gen5 MARKET_ITEM mismatch");
    require(it.has_bones && it.bones_offset[0] == -5, "Gen5 HAS_BONES mismatch");
}

void testGen6V1057(const fs::path& dir) {
    ByteWriter w;
    writeDatHeader(w, 0x66667777u, 100, 3);
    // Item 100: NO_MOVE_ANIMATION(0x10), WRITABLE_ONCE(0x09), DEFAULT_ACTION(0x23), HAS_BONES(0x27), USABLE(0xFE)
    w.u8(0x10); w.u8(0x09); w.u16(200); w.u8(0x23); w.u16(2);
    w.u8(0x27); for (int i = 0; i < 8; ++i) w.s16(static_cast<int16_t>(i + 1));
    w.u8(0xFE); w.u8(0xFF);
    writeTextureGroup(w, 1, 1, 2, true, true, true, {70001u, 70002u}, {{120u, 180u}, {200u, 300u}});

    // Outfit 1: 2 frame groups (idle=0, walk=1)
    w.u8(0xFF); w.u8(2);
    w.u8(0); writeTextureGroup(w, 1, 1, 1, true, true, true, {80001u});
    w.u8(1); writeTextureGroup(w, 1, 1, 2, true, true, true, {80002u, 80003u}, {{90u, 110u}, {140u, 160u}});
    // Outfit 2: group_count == 0
    w.u8(0xFF); w.u8(0);
    // Outfit 3: idle + dummy group_type == 2
    w.u8(0xFF); w.u8(2);
    w.u8(0); writeTextureGroup(w, 1, 1, 1, true, true, true, {80010u});
    w.u8(2); for (int i = 0; i < 7; ++i) w.u8(0);

    const fs::path p = dir / "gen6.dat";
    w.writeFile(p);

    const DatResult res = DatReaderFactory::read(p, 1057, 0x66667777u);
    require(res.success && res.items.size() == 1 && res.outfits.size() == 3, "Gen6 DAT failed: " + res.error);
    const auto& it = res.items[0];
    require(it.no_move_animation && it.writable_once && it.max_text_length == 200, "Gen6 item flags mismatch");
    require(it.has_default_action && it.default_action == 2 && it.has_bones && it.usable, "Gen6 extra flags mismatch");
    require(it.sprite_ids == std::vector<uint32_t>({70001u, 70002u}), "Gen6 extended sprites mismatch");
    require(it.frame_durations.size() == 2 && it.total_duration == 400, "Gen6 item durations mismatch");

    const auto& o1 = res.outfits[0];
    require(o1.has_frame_groups && o1.idle_sprite_ids == std::vector<uint32_t>{80001u}, "Outfit 1 idle mismatch");
    require(o1.walk_sprite_ids == std::vector<uint32_t>({80002u, 80003u}), "Outfit 1 walk sprites mismatch");
    require(o1.walk_frame_durations.size() == 2 && o1.walk_total_duration == 250, "Outfit 1 walk durations mismatch");
    require(res.outfits[1].sprite_ids == std::vector<uint32_t>{0u}, "Outfit 2 group_count==0 placeholder mismatch");
    require(res.outfits[2].sprite_ids == std::vector<uint32_t>{80010u}, "Outfit 3 dummy group_type==2 mismatch");
}

void testSprReaderAndISpriteSource(const fs::path& dir) {
    // Build valid extended .spr with 2 sprites:
    // sprite 1: 2 transparent pixels, 2 colored RGBA pixels (10,20,30,255) & (40,50,60,128)
    // sprite 2: offset = 0 (empty)
    ByteWriter w;
    w.u32(0x12345678u); // signature
    w.u32(2u);          // sprite_count
    const uint32_t sprite1_offset = 8u + 2u * 4u;
    w.u32(sprite1_offset);
    w.u32(0u);

    // Sprite 1 payload: 3-byte transparent color key (0xFF, 0x00, 0xFF) + u16 chunk size + RLE
    w.u8(0xFF);
    w.u8(0x00);
    w.u8(0xFF);
    // RLE: 2 transparent + 2 colored (8 bytes) = 12 bytes
    w.u16(12u);
    w.u16(2u); // transparent
    w.u16(2u); // colored
    w.u8(10); w.u8(20); w.u8(30); w.u8(255);
    w.u8(40); w.u8(50); w.u8(60); w.u8(128);

    const fs::path sprPath = dir / "valid.spr";
    w.writeFile(sprPath);

    SprReader reader;
    const SprResult badSig = reader.open(sprPath, 0x99999999u, true, true);
    require(!badSig.success, "SprReader should reject mismatched signature");

    const SprResult ok = reader.open(sprPath, 0x12345678u, true, true);
    require(ok.success && ok.sprite_count == 2, "SprReader open failed: " + ok.error);

    ISpriteSource& src = reader;
    require(src.getSpriteCount() == 2 && src.getSignature() == 0x12345678u && src.isTransparent(),
            "ISpriteSource metadata mismatch");
    require(src.getSpriteDimensions(1) == std::pair<uint16_t, uint16_t>(32, 32),
            "SprReader dimensions should be 32x32");

    // Fast visibility checks BEFORE decoding/caching
    require(src.hasVisiblePixels(1), "SprReader hasVisiblePixels(1) should be true before decode");
    require(!src.hasVisiblePixels(2), "SprReader hasVisiblePixels(2) (offset 0) should be false");
    require(!src.hasVisiblePixels(0), "SprReader hasVisiblePixels(0) should be false");
    require(!src.hasVisiblePixels(99), "SprReader hasVisiblePixels(99) out-of-range should be false");

    const auto decoded1 = src.loadDecodedSprite(1);
    require(decoded1.has_value() && decoded1->valid() && decoded1->width == 32 && decoded1->height == 32,
            "SprReader loadDecodedSprite(1) failed");
    require(src.hasVisiblePixels(1), "SprReader hasVisiblePixels(1) should remain true after decode");
    require(decoded1->rgba_data[0] == 0 && decoded1->rgba_data[3] == 0, "Transparent pixel mismatch");
    require(decoded1->rgba_data[8] == 10 && decoded1->rgba_data[9] == 20 &&
            decoded1->rgba_data[10] == 30 && decoded1->rgba_data[11] == 255,
            "Colored pixel 0 RGBA mismatch");
    require(decoded1->rgba_data[12] == 40 && decoded1->rgba_data[15] == 128,
            "Colored pixel 1 RGBA mismatch");

    const auto decoded0 = src.loadDecodedSprite(0);
    require(decoded0.has_value() && decoded0->valid(), "Blank sprite 0 should decode validly");

    // Visibility edge cases: zero-length payload, all-zero-alpha RGBA, and opaque RGB
    {
        ByteWriter visSpr;
        visSpr.u32(0x22222222u);
        visSpr.u32(3u);
        const uint32_t off1 = 8u + 3u * 4u; // zero-length payload (5 bytes)
        const uint32_t off2 = off1 + 5u;    // RGBA with 1 colored pixel having alpha=0 (5 + 8 = 13 bytes)
        const uint32_t off3 = off2 + 13u;   // RGB with 1 colored pixel (5 + 7 = 12 bytes)
        visSpr.u32(off1);
        visSpr.u32(off2);
        visSpr.u32(off3);
        // Sprite 1: size = 0
        visSpr.u8(0xFF); visSpr.u8(0x00); visSpr.u8(0xFF);
        visSpr.u16(0u);
        // Sprite 2: RGBA 1 transparent + 1 colored with alpha=0
        visSpr.u8(0xFF); visSpr.u8(0x00); visSpr.u8(0xFF);
        visSpr.u16(8u);
        visSpr.u16(1u); visSpr.u16(1u);
        visSpr.u8(10); visSpr.u8(20); visSpr.u8(30); visSpr.u8(0);
        // Sprite 3: RGB (3 bpp) 1 transparent + 1 colored
        visSpr.u8(0xFF); visSpr.u8(0x00); visSpr.u8(0xFF);
        visSpr.u16(7u);
        visSpr.u16(1u); visSpr.u16(1u);
        visSpr.u8(10); visSpr.u8(20); visSpr.u8(30);

        const fs::path visPath = dir / "vis_edges.spr";
        visSpr.writeFile(visPath);

        SprReader rgbaReader;
        require(rgbaReader.open(visPath, 0x22222222u, true, true).success, "vis RGBA open failed");
        require(!rgbaReader.hasVisiblePixels(1), "Zero-payload sprite must have no visible pixels");
        require(!rgbaReader.hasVisiblePixels(2), "All-zero-alpha RGBA sprite must have no visible pixels");

        SprReader rgbReader;
        require(rgbReader.open(visPath, 0x22222222u, true, false).success, "vis RGB open failed");
        require(!rgbReader.hasVisiblePixels(1), "Zero-payload RGB sprite must have no visible pixels");
        require(rgbReader.hasVisiblePixels(3), "Opaque RGB colored sprite must have visible pixels");
    }

    // Corrupt offset (< min_valid_offset) and RLE overflow bounds checks
    ByteWriter badOffset;
    badOffset.u32(1u);
    badOffset.u32(1u);
    badOffset.u32(4u); // < 12
    const fs::path badOffsetPath = dir / "bad_offset.spr";
    badOffset.writeFile(badOffsetPath);
    SprReader badReader;
    require(badReader.open(badOffsetPath, 0, true, true).success, "open should succeed before lazy load");
    require(badReader.loadSprite(1) == nullptr, "SprReader must reject offset < min_valid_offset");

    // Truncated payload length
    ByteWriter trunc;
    trunc.u32(1u);
    trunc.u32(1u);
    trunc.u32(12u);
    trunc.u8(0); trunc.u8(0); trunc.u8(0);
    trunc.u16(500u); // claims 500 bytes, file ends here
    const fs::path truncPath = dir / "trunc.spr";
    trunc.writeFile(truncPath);
    SprReader truncReader;
    require(truncReader.open(truncPath, 0, true, true).success, "trunc open failed");
    require(truncReader.loadSprite(1) == nullptr, "SprReader must reject payload length overflow");

    // RLE pixel overflow (> 1024 transparent) should stop safely without crash or out-of-bounds
    SpriteData rleOverflow;
    rleOverflow.is_empty = false;
    rleOverflow.compressed_pixels = {0x10, 0x05, 0x01, 0x00, 255, 0, 0, 255}; // 1296 transparent > 1024
    require(rleOverflow.decode(true) && rleOverflow.rgba_data.size() == SpriteData::RGBA_SIZE,
            "RLE overflow must clamp safely");
    require(rleOverflow.rgba_data[0] == 0 && rleOverflow.rgba_data[3] == 0,
            "Overflow colored write must not occur");
}

void writeGzipFixtureFile(const fs::path& path, std::span<const uint8_t> data) {
    struct DeflateGuard {
        z_stream zs{};
        bool active = false;
        ~DeflateGuard() {
            if (active) {
                deflateEnd(&zs);
            }
        }
    } guard;

    require(deflateInit2(&guard.zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED,
                         16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY) == Z_OK,
            "zlib deflateInit2 failed in DatReaderTests");
    guard.active = true;

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    require(out.is_open(), "Failed to open gzip fixture for writing");

    guard.zs.next_in = data.empty() ? nullptr : reinterpret_cast<const Bytef*>(data.data());
    guard.zs.avail_in = static_cast<uInt>(data.size());

    std::array<uint8_t, 16384> out_buf{};
    while (true) {
        guard.zs.next_out = out_buf.data();
        guard.zs.avail_out = static_cast<uInt>(out_buf.size());
        const int ret = deflate(&guard.zs, Z_FINISH);
        require(ret == Z_OK || ret == Z_STREAM_END || ret == Z_BUF_ERROR,
                "zlib deflate failed in DatReaderTests");
        const size_t produced = out_buf.size() - guard.zs.avail_out;
        if (produced > 0) {
            out.write(reinterpret_cast<const char*>(out_buf.data()),
                      static_cast<std::streamsize>(produced));
            require(out.good(), "Failed writing gzip fixture bytes");
        }
        if (ret == Z_STREAM_END) {
            break;
        }
    }
    out.close();
    require(!out.fail(), "Failed closing gzip fixture file");
}

void testGzipCodec(const fs::path& dir) {
    const std::array<uint8_t, 2> gzMagic{0x1F, 0x8B};
    const std::array<uint8_t, 4> otbmMagic{'O', 'T', 'B', 'M'};
    require(GzipCodec::isGzipMagic(gzMagic), "isGzipMagic should match 1F 8B");
    require(!GzipCodec::isGzipMagic(otbmMagic), "isGzipMagic should reject OTBM");
    require(!GzipCodec::isGzipMagic(std::span<const uint8_t>(gzMagic).subspan(0, 1)),
            "isGzipMagic should reject < 2 bytes");

    std::vector<uint8_t> payload(4096);
    for (size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<uint8_t>((i * 31u + 7u) & 0xFFu);
    }

    const fs::path gzPath = dir / "sample.bin.gz";
    std::string error;
    writeGzipFixtureFile(gzPath, payload);
    require(GzipCodec::isGzipFile(gzPath), "isGzipFile should return true");

    std::vector<uint8_t> full;
    require(GzipCodec::decompressFile(gzPath, full, error), "decompressFile failed: " + error);
    require(full == payload, "GzipCodec full round-trip mismatch");

    std::vector<uint8_t> prefix;
    require(GzipCodec::decompressPrefix(gzPath, 128, prefix, error), "decompressPrefix failed: " + error);
    require(prefix.size() == 128 &&
            std::equal(prefix.begin(), prefix.end(), payload.begin()),
            "GzipCodec decompressPrefix content mismatch");
}

fs::path resolveTestyDir() {
    fs::path testyDir = "C:/Users/karol/OneDrive/Desktop/Testy";
#ifdef _WIN32
    char* raw = nullptr;
    size_t len = 0;
    if (_dupenv_s(&raw, &len, "TME_TESTY_DIR") == 0 && raw != nullptr) {
        if (*raw != '\0') testyDir = raw;
        std::free(raw);
    }
#else
    if (const char* envDir = std::getenv("TME_TESTY_DIR")) {
        if (*envDir != '\0') testyDir = envDir;
    }
#endif
    return testyDir;
}

void testConditionalTestyClients() {
    const fs::path testyDir = resolveTestyDir();
    if (!fs::exists(testyDir)) {
        std::cout << "[DatReaderTests] Skipping Testy check (directory not found)\n";
        return;
    }

    struct ClientCase {
        const char* folder;
        uint32_t version;
        bool spr_extended;
    };
    const std::array<ClientCase, 4> cases{{
        {"Tibia740", 740, false},
        {"Tibia800", 800, false},
        {"Tibia860", 860, false},
        {"Tibia1098", 1098, true},
    }};

    for (const auto& c : cases) {
        const fs::path dir = testyDir / c.folder;
        const fs::path datPath = dir / "Tibia.dat";
        const fs::path sprPath = dir / "Tibia.spr";
        if (!fs::exists(datPath) || !fs::exists(sprPath)) {
            continue;
        }
        const DatResult dat = DatReaderFactory::read(datPath, c.version);
        require(dat.success && !dat.items.empty(),
                std::string(c.folder) + " DAT failed: " + dat.error);

        SprReader spr;
        const SprResult sprRes = spr.open(sprPath, 0, c.spr_extended, false);
        require(sprRes.success && sprRes.sprite_count > 0,
                std::string(c.folder) + " SPR failed: " + sprRes.error);

        bool decodedOne = false;
        for (const auto& item : dat.items) {
            if (!item.sprite_ids.empty() && item.sprite_ids[0] != 0) {
                auto dec = spr.loadDecodedSprite(item.sprite_ids[0]);
                require(dec.has_value() && dec->valid(),
                        std::string(c.folder) + " sample sprite decode failed");
                decodedOne = true;
                break;
            }
        }
        require(decodedOne, std::string(c.folder) + " had no non-zero sprite to decode");
        std::cout << "[Testy] " << c.folder << ": datSig=0x" << std::hex << dat.signature << std::dec
                  << " items=" << dat.items.size() << " outfits=" << dat.outfits.size()
                  << " sprites=" << sprRes.sprite_count << "\n";
    }
}

} // namespace

int main() {
    try {
        TempDirGuard tmp("tme-dat-reader-tests");
        testGen1V710(tmp.path);
        testGen2V740(tmp.path);
        testGen3V755(tmp.path);
        testGen4V780(tmp.path);
        testGen5V860(tmp.path);
        testGen6V1057(tmp.path);
        testSprReaderAndISpriteSource(tmp.path);
        testGzipCodec(tmp.path);
        testConditionalTestyClients();
        std::cout << "DatReaderTests PASSED\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "DatReaderTests FAILED: " << e.what() << "\n";
        return 1;
    }
}
