#include "IO/Protobuf/AppearancesCodec.h"
#include "IO/Protobuf/CatalogContentCodec.h"
#include "IO/Protobuf/CipBmpLzma.h"
#include "IO/Protobuf/ProtobufSpriteStore.h"
#include "IO/Protobuf/ProtobufToDatConverter.h"
#include <lzma.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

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

void writeLeU16(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
}

void writeLeU32(std::vector<uint8_t>& buf, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        buf.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
    }
}

void writeLeU64(std::vector<uint8_t>& buf, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        buf.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
    }
}

// Build a 384x384 BMP (24bpp or 32bpp, bottom-up or top-down) from top-down RGBA input.
std::vector<uint8_t> buildBmp384(const std::vector<uint8_t>& topDownRgba, uint16_t bpp, bool topDown) {
    constexpr int W = CipBmpLzma::kSheetDimension;
    constexpr int H = CipBmpLzma::kSheetDimension;
    const size_t rowStride = ((static_cast<size_t>(W) * bpp + 31u) / 32u) * 4u;
    const uint32_t pixelOffset = 54u;
    const uint32_t imgSize = static_cast<uint32_t>(rowStride * H);

    std::vector<uint8_t> bmp;
    bmp.reserve(pixelOffset + imgSize);
    // BITMAPFILEHEADER (14 bytes)
    bmp.push_back('B');
    bmp.push_back('M');
    writeLeU32(bmp, pixelOffset + imgSize);
    writeLeU16(bmp, 0);
    writeLeU16(bmp, 0);
    writeLeU32(bmp, pixelOffset);
    // BITMAPINFOHEADER (40 bytes)
    writeLeU32(bmp, 40u);
    writeLeU32(bmp, static_cast<uint32_t>(W));
    writeLeU32(bmp, static_cast<uint32_t>(topDown ? -H : H));
    writeLeU16(bmp, 1u);
    writeLeU16(bmp, bpp);
    writeLeU32(bmp, 0u); // BI_RGB
    writeLeU32(bmp, imgSize);
    writeLeU32(bmp, 0u);
    writeLeU32(bmp, 0u);
    writeLeU32(bmp, 0u);
    writeLeU32(bmp, 0u);

    bmp.resize(pixelOffset + imgSize, 0u);
    for (int dstRow = 0; dstRow < H; ++dstRow) {
        const int srcRow = topDown ? dstRow : (H - 1 - dstRow);
        const uint8_t* src = topDownRgba.data() + static_cast<size_t>(srcRow) * W * 4u;
        uint8_t* dst = bmp.data() + pixelOffset + static_cast<size_t>(dstRow) * rowStride;
        for (int col = 0; col < W; ++col) {
            const uint8_t r = src[col * 4 + 0];
            const uint8_t g = src[col * 4 + 1];
            const uint8_t b = src[col * 4 + 2];
            const uint8_t a = src[col * 4 + 3];
            if (bpp == 24u) {
                if (a == 0u) {
                    dst[col * 3 + 0] = 0xFFu; // B
                    dst[col * 3 + 1] = 0x00u; // G
                    dst[col * 3 + 2] = 0xFFu; // R (magenta key)
                } else {
                    dst[col * 3 + 0] = b;
                    dst[col * 3 + 1] = g;
                    dst[col * 3 + 2] = r;
                }
            } else {
                dst[col * 4 + 0] = b;
                dst[col * 4 + 1] = g;
                dst[col * 4 + 2] = r;
                dst[col * 4 + 3] = a;
            }
        }
    }
    return bmp;
}

std::vector<uint8_t> encodeCipBmpLzma(const std::vector<uint8_t>& bmp) {
    lzma_options_lzma opt{};
    require(!lzma_lzma_preset(&opt, LZMA_PRESET_DEFAULT), "lzma_lzma_preset failed");
    opt.dict_size = 65536u;

    const lzma_filter filters[2]{
        lzma_filter{LZMA_FILTER_LZMA1, &opt},
        lzma_filter{LZMA_VLI_UNKNOWN, nullptr},
    };
    lzma_stream strm = LZMA_STREAM_INIT;
    require(lzma_raw_encoder(&strm, filters) == LZMA_OK, "lzma_raw_encoder init failed");

    std::vector<uint8_t> raw;
    strm.next_in = bmp.data();
    strm.avail_in = bmp.size();
    std::array<uint8_t, 65536> outBuf{};
    lzma_ret ret = LZMA_OK;
    do {
        strm.next_out = outBuf.data();
        strm.avail_out = outBuf.size();
        ret = lzma_code(&strm, LZMA_FINISH);
        require(ret == LZMA_OK || ret == LZMA_STREAM_END, "lzma_code encode failed");
        raw.insert(raw.end(), outBuf.data(), outBuf.data() + (outBuf.size() - strm.avail_out));
    } while (ret != LZMA_STREAM_END);
    lzma_end(&strm);

    std::vector<uint8_t> out;
    out.push_back(0x00u);
    out.push_back(0x00u);
    out.insert(out.end(), CipBmpLzma::kCipMagic.begin(), CipBmpLzma::kCipMagic.end());

    uint64_t v = bmp.size();
    while (v >= 0x80u) {
        out.push_back(static_cast<uint8_t>((v & 0x7Fu) | 0x80u));
        v >>= 7u;
    }
    out.push_back(static_cast<uint8_t>(v));

    const uint8_t lclppb = static_cast<uint8_t>((opt.pb * 5u + opt.lp) * 9u + opt.lc);
    out.push_back(lclppb);
    writeLeU32(out, opt.dict_size);
    writeLeU64(out, bmp.size());
    out.insert(out.end(), raw.begin(), raw.end());
    return out;
}

void writeBytesToFile(const fs::path& p, const std::vector<uint8_t>& bytes) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    require(f.is_open(), "Failed to create file: " + p.string());
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    require(f.good(), "Failed to write file: " + p.string());
}

void setPixel(std::vector<uint8_t>& sheet, int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    const size_t idx = (static_cast<size_t>(y) * CipBmpLzma::kSheetDimension + static_cast<size_t>(x)) * 4u;
    sheet[idx + 0] = r;
    sheet[idx + 1] = g;
    sheet[idx + 2] = b;
    sheet[idx + 3] = a;
}

struct PbEncoder {
    std::vector<uint8_t> buf;
    void varint(uint64_t v) {
        while (v >= 0x80u) {
            buf.push_back(static_cast<uint8_t>((v & 0x7Fu) | 0x80u));
            v >>= 7u;
        }
        buf.push_back(static_cast<uint8_t>(v));
    }
    void tagVarint(uint32_t field, uint64_t v) {
        varint((static_cast<uint64_t>(field) << 3u) | 0u);
        varint(v);
    }
    void tagI32(uint32_t field, int32_t v) {
        tagVarint(field, static_cast<uint32_t>(v));
    }
    void tagBytes(uint32_t field, const std::vector<uint8_t>& bytes) {
        varint((static_cast<uint64_t>(field) << 3u) | 2u);
        varint(bytes.size());
        buf.insert(buf.end(), bytes.begin(), bytes.end());
    }
    void tagString(uint32_t field, const std::string& s) {
        varint((static_cast<uint64_t>(field) << 3u) | 2u);
        varint(s.size());
        buf.insert(buf.end(), s.begin(), s.end());
    }
};

void testCatalogAndSpriteStore(const fs::path& assetsDir) {
    // Verify 4 layout types
    const auto l0 = CatalogContentCodec::spriteSheetLayoutInfo(0);
    const auto l1 = CatalogContentCodec::spriteSheetLayoutInfo(1);
    const auto l2 = CatalogContentCodec::spriteSheetLayoutInfo(2);
    const auto l3 = CatalogContentCodec::spriteSheetLayoutInfo(3);
    require(l0 && l0->width == 32 && l0->height == 32 && l0->columns == 12 && l0->rows == 12, "Type 0 layout mismatch");
    require(l1 && l1->width == 32 && l1->height == 64 && l1->columns == 12 && l1->rows == 6, "Type 1 layout mismatch");
    require(l2 && l2->width == 64 && l2->height == 32 && l2->columns == 6 && l2->rows == 12, "Type 2 layout mismatch");
    require(l3 && l3->width == 64 && l3->height == 64 && l3->columns == 6 && l3->rows == 6, "Type 3 layout mismatch");
    require(CatalogContentCodec::findSpriteSheetLayout(64, 32) == std::optional<uint8_t>(2), "findSpriteSheetLayout mismatch");

    // Sheet 0: type 0 (32x32), 24bpp bottom-up with magenta key
    std::vector<uint8_t> rgba0(CipBmpLzma::kSheetRgbaBytes, 0u);
    setPixel(rgba0, 0, 0, 0, 0, 0, 0);          // sprite 1 (0,0) -> magenta -> transparent
    setPixel(rgba0, 1, 0, 11, 22, 33, 255);     // sprite 1 (1,0)
    setPixel(rgba0, 32, 0, 44, 55, 66, 255);    // sprite 2 (col 1, row 0) -> (0,0)
    const auto lz0 = encodeCipBmpLzma(buildBmp384(rgba0, 24, false));
    writeBytesToFile(assetsDir / "sheet0.bmp.lzma", lz0);

    // Verify CipBmpLzma directly on 24bpp
    std::vector<uint8_t> dec0;
    CipBmpLzma::DecodeScratch decode_scratch;
    std::string err;
    require(CipBmpLzma::decodeFile(assetsDir / "sheet0.bmp.lzma", dec0, decode_scratch, err), "CipBmpLzma 24bpp failed: " + err);
    require(dec0.size() == CipBmpLzma::kSheetRgbaBytes, "CipBmpLzma output size mismatch");
    require(dec0[0] == 0 && dec0[3] == 0 && dec0[4] == 11 && dec0[5] == 22 && dec0[6] == 33 && dec0[7] == 255,
            "CipBmpLzma 24bpp magenta/pixel mismatch");

    // Sheet 1: type 1 (32x64), 32bpp top-down
    std::vector<uint8_t> rgba1(CipBmpLzma::kSheetRgbaBytes, 0u);
    setPixel(rgba1, 31, 63, 77, 88, 99, 128); // sprite 145 bottom-right
    writeBytesToFile(assetsDir / "sheet1.bmp.lzma", encodeCipBmpLzma(buildBmp384(rgba1, 32, true)));

    // Sheet 2: type 2 (64x32), 32bpp bottom-up
    std::vector<uint8_t> rgba2(CipBmpLzma::kSheetRgbaBytes, 0u);
    setPixel(rgba2, 63, 31, 100, 110, 120, 200); // sprite 217 bottom-right
    writeBytesToFile(assetsDir / "sheet2.bmp.lzma", encodeCipBmpLzma(buildBmp384(rgba2, 32, false)));

    // Sheet 3: type 3 (64x64), 24bpp
    std::vector<uint8_t> rgba3(CipBmpLzma::kSheetRgbaBytes, 0u);
    setPixel(rgba3, 63, 63, 210, 220, 230, 255); // sprite 289 bottom-right
    writeBytesToFile(assetsDir / "sheet3.bmp.lzma", encodeCipBmpLzma(buildBmp384(rgba3, 24, false)));

    const std::string catalogJson = R"([
        {"type":"appearances","file":"appearances.dat"},
        {"type":"sprite","file":"sheet0.bmp.lzma","spritetype":0,"firstspriteid":1,"lastspriteid":144,"area":1234},
        {"type":"sprite","file":"sheet1.bmp.lzma","spritetype":1,"firstspriteid":145,"lastspriteid":216,"area":1234},
        {"type":"sprite","file":"sheet2.bmp.lzma","spritetype":2,"firstspriteid":217,"lastspriteid":288,"area":1234},
        {"type":"sprite","file":"sheet3.bmp.lzma","spritetype":3,"firstspriteid":289,"lastspriteid":324,"area":1234}
    ])";
    const fs::path catPath = assetsDir / "catalog-content.json";
    writeBytesToFile(catPath, std::vector<uint8_t>(catalogJson.begin(), catalogJson.end()));

    CatalogContentDocument doc;
    require(CatalogContentCodec::loadFromFile(catPath, doc, err), "CatalogContentCodec failed: " + err);
    require(doc.appearancesFile() == std::optional<std::string>("appearances.dat"), "appearancesFile mismatch");
    require(doc.spriteSheets().size() == 4 && doc.maxSpriteId() == 324, "Catalog spriteSheets/maxId mismatch");
    std::vector<std::string> warnings;
    require(doc.validate(warnings, err), "Catalog validate failed: " + err);

    auto store = ProtobufSpriteStore::createFromCatalogFile(catPath, err);
    require(store != nullptr, "ProtobufSpriteStore::createFromCatalogFile failed: " + err);
    ISpriteSource& src = *store;
    require(src.getSpriteCount() == 324 && src.isTransparent(), "ProtobufSpriteStore metadata mismatch");
    require(src.getSpriteDimensions(1) == std::pair<uint16_t, uint16_t>(32, 32), "Sprite 1 dims mismatch");
    require(src.getSpriteDimensions(145) == std::pair<uint16_t, uint16_t>(32, 64), "Sprite 145 dims mismatch");
    require(src.getSpriteDimensions(217) == std::pair<uint16_t, uint16_t>(64, 32), "Sprite 217 dims mismatch");
    require(src.getSpriteDimensions(289) == std::pair<uint16_t, uint16_t>(64, 64), "Sprite 289 dims mismatch");

    auto s1 = src.loadDecodedSprite(1);
    require(s1 && s1->width == 32 && s1->height == 32 && s1->rgba_data[3] == 0 &&
            s1->rgba_data[4] == 11 && s1->rgba_data[5] == 22 && s1->rgba_data[6] == 33,
            "Sprite 1 pixels mismatch");

    auto s2 = src.loadDecodedSprite(2);
    require(s2 && s2->rgba_data[0] == 44 && s2->rgba_data[1] == 55 && s2->rgba_data[2] == 66,
            "Sprite 2 pixels mismatch");

    auto s145 = src.loadDecodedSprite(145);
    require(s145 && s145->width == 32 && s145->height == 64 &&
            s145->rgba_data[(63u * 32u + 31u) * 4u + 3u] == 128,
            "Sprite 145 (32x64) pixels mismatch");

    auto s217 = src.loadDecodedSprite(217);
    require(s217 && s217->width == 64 && s217->height == 32 &&
            s217->rgba_data[(31u * 64u + 63u) * 4u + 0u] == 100 &&
            s217->rgba_data[(31u * 64u + 63u) * 4u + 3u] == 200,
            "Sprite 217 (64x32) pixels mismatch");

    auto s289 = src.loadDecodedSprite(289);
    require(s289 && s289->width == 64 && s289->height == 64 &&
            s289->rgba_data[(63u * 64u + 63u) * 4u + 0u] == 210,
            "Sprite 289 (64x64) pixels mismatch");

    require(src.hasVisiblePixels(1), "ProtobufSpriteStore hasVisiblePixels(1) should be true");
    require(src.hasVisiblePixels(145), "ProtobufSpriteStore hasVisiblePixels(145) should be true");
    require(!src.hasVisiblePixels(3), "ProtobufSpriteStore blank 32x32 cell (sprite 3) must be false");
    require(!src.hasVisiblePixels(146), "ProtobufSpriteStore blank 32x64 cell (sprite 146) must be false");
    require(!src.hasVisiblePixels(0), "ProtobufSpriteStore hasVisiblePixels(0) must be false");
    require(!src.hasVisiblePixels(9999), "ProtobufSpriteStore out-of-range sprite must be false");
}

void testProtobufSpriteStoreUncachedAndThreadLocalSafety(const fs::path& assetsDir) {
    const fs::path catPath = assetsDir / "catalog-content.json";
    std::string err;
    auto store = ProtobufSpriteStore::createFromCatalogFile(catPath, err);
    require(store != nullptr, "ProtobufSpriteStore reload failed: " + err);

    const std::array<uint32_t, 5> sampleIds{1u, 2u, 145u, 217u, 289u};
    std::vector<DecodedSprite> baselines;
    baselines.reserve(sampleIds.size());
    for (const uint32_t id : sampleIds) {
        const auto uncached = store->loadDecodedSpriteUncached(id);
        const auto cached = store->loadDecodedSprite(id);
        require(uncached.has_value() && cached.has_value() &&
                    uncached->width == cached->width &&
                    uncached->height == cached->height &&
                    uncached->rgba_data == cached->rgba_data,
                "loadDecodedSpriteUncached must match loadDecodedSprite pixel-for-pixel");
        baselines.push_back(*uncached);
    }
    require(!store->loadDecodedSpriteUncached(0u).has_value() &&
                !store->loadDecodedSpriteUncached(9999u).has_value(),
            "loadDecodedSpriteUncached must return nullopt for out-of-range IDs");

    std::atomic<size_t> failures{0u};
    {
        std::vector<std::jthread> workers;
        workers.reserve(4u);
        for (size_t w = 0u; w < 3u; ++w) {
            workers.emplace_back([&, w]() {
                auto reader = store->createThreadLocalReader();
                if (!reader || reader->getSpriteCount() != 324u ||
                    reader->getContentFingerprint() != store->getContentFingerprint()) {
                    failures.fetch_add(1u, std::memory_order_relaxed);
                    return;
                }
                for (int iter = 0; iter < 12; ++iter) {
                    for (size_t i = 0u; i < sampleIds.size(); ++i) {
                        const size_t idx = (i + w + static_cast<size_t>(iter)) % sampleIds.size();
                        const uint32_t id = sampleIds[idx];
                        const auto dims = reader->getSpriteDimensions(id);
                        const auto sp = reader->loadDecodedSpriteUncached(id);
                        if (!sp.has_value() ||
                            dims.first != baselines[idx].width ||
                            dims.second != baselines[idx].height ||
                            sp->width != baselines[idx].width ||
                            sp->height != baselines[idx].height ||
                            sp->rgba_data != baselines[idx].rgba_data ||
                            !reader->hasVisiblePixels(id) ||
                            reader->hasVisiblePixels(3u)) {
                            failures.fetch_add(1u, std::memory_order_relaxed);
                        }
                    }
                }
            });
        }
        workers.emplace_back([&]() {
            for (int iter = 0; iter < 12; ++iter) {
                for (size_t i = 0u; i < sampleIds.size(); ++i) {
                    const uint32_t id = sampleIds[i];
                    const auto u = store->loadDecodedSpriteUncached(id);
                    const auto c = store->loadDecodedSprite(id);
                    if (!u.has_value() || !c.has_value() ||
                        u->rgba_data != baselines[i].rgba_data ||
                        c->rgba_data != baselines[i].rgba_data) {
                        failures.fetch_add(1u, std::memory_order_relaxed);
                    }
                }
            }
        });
    }
    require(failures.load() == 0u,
            "Concurrent ProtobufSpriteStore uncached/ThreadLocalReader decode mismatch");

    // ThreadLocalReader retains immutable sheet index safely after store is released.
    auto detached_reader = store->createThreadLocalReader();
    require(detached_reader != nullptr, "detached createThreadLocalReader failed");
    store.reset();
    const auto after_drop = detached_reader->loadDecodedSpriteUncached(289u);
    require(after_drop.has_value() && after_drop->rgba_data == baselines[4].rgba_data,
            "ThreadLocalReader must remain valid after parent ProtobufSpriteStore is destroyed");
}

void testAppearancesAndConverter(const fs::path& assetsDir) {
    // Object 100
    PbEncoder ph1, ph2, animObj;
    ph1.tagVarint(1, 100); ph1.tagVarint(2, 200);
    ph2.tagVarint(1, 300); ph2.tagVarint(2, 400);
    animObj.tagVarint(1, 0);
    animObj.tagVarint(2, 1); // synchronized
    animObj.tagVarint(4, 0); // Infinite
    animObj.tagBytes(6, ph1.buf);
    animObj.tagBytes(6, ph2.buf);

    PbEncoder siObj;
    siObj.tagVarint(1, 1); siObj.tagVarint(2, 1); siObj.tagVarint(3, 1); siObj.tagVarint(4, 1);
    siObj.tagVarint(5, 1); siObj.tagVarint(5, 2);
    siObj.tagBytes(6, animObj.buf);

    PbEncoder fgObj;
    fgObj.tagVarint(1, 2); // ObjectInitial
    fgObj.tagBytes(3, siObj.buf);

    PbEncoder bank, writeMsg, lightMsg, shiftMsg, heightMsg, automapMsg, marketMissingCat, flags;
    bank.tagVarint(1, 120);
    writeMsg.tagVarint(1, 128);
    lightMsg.tagVarint(1, 7); lightMsg.tagVarint(2, 215);
    shiftMsg.tagI32(1, -4); shiftMsg.tagI32(2, 8);
    heightMsg.tagVarint(1, 16);
    automapMsg.tagVarint(1, 42);
    marketMissingCat.tagString(4, "magic grass");
    flags.tagBytes(1, bank.buf);
    flags.tagVarint(2, 1);  // clip
    flags.tagVarint(6, 1);  // cumulative
    flags.tagVarint(7, 1);  // usable
    flags.tagBytes(10, writeMsg.buf);
    flags.tagVarint(18, 1); // take
    flags.tagBytes(23, lightMsg.buf);
    flags.tagBytes(26, shiftMsg.buf);
    flags.tagBytes(27, heightMsg.buf);
    flags.tagBytes(30, automapMsg.buf);
    flags.tagBytes(36, marketMissingCat.buf);

    PbEncoder obj;
    obj.tagVarint(1, 100);
    obj.tagBytes(2, fgObj.buf);
    obj.tagBytes(3, flags.buf);
    obj.tagString(4, "magic grass");

    // Object 101 with explicit market category (Shields = 13)
    PbEncoder marketShield, flags101, obj101;
    marketShield.tagVarint(1, 13);
    marketShield.tagString(4, "dragon shield");
    flags101.tagBytes(36, marketShield.buf);
    obj101.tagVarint(1, 101);
    obj101.tagBytes(2, fgObj.buf);
    obj101.tagBytes(3, flags101.buf);
    obj101.tagString(4, "dragon shield");

    // Outfit 1 with 2 frame groups
    PbEncoder siIdle, fgIdle, phW1, phW2, animWalk, siWalk, fgWalk, outfit;
    siIdle.tagVarint(5, 145);
    fgIdle.tagVarint(1, 0); fgIdle.tagBytes(3, siIdle.buf);

    phW1.tagVarint(1, 80); phW1.tagVarint(2, 120);
    phW2.tagVarint(1, 90); phW2.tagVarint(2, 130);
    animWalk.tagBytes(6, phW1.buf); animWalk.tagBytes(6, phW2.buf);
    siWalk.tagVarint(5, 217); siWalk.tagVarint(5, 218);
    siWalk.tagBytes(6, animWalk.buf);
    fgWalk.tagVarint(1, 1); fgWalk.tagBytes(3, siWalk.buf);

    outfit.tagVarint(1, 1);
    outfit.tagBytes(2, fgIdle.buf);
    outfit.tagBytes(2, fgWalk.buf);

    PbEncoder special;
    special.tagVarint(1, 3031);

    PbEncoder root;
    root.tagBytes(1, obj.buf);
    root.tagBytes(1, obj101.buf);
    root.tagBytes(2, outfit.buf);
    root.tagBytes(5, special.buf);

    const fs::path appPath = assetsDir / "appearances.dat";
    writeBytesToFile(appPath, root.buf);

    ProtobufAppearancesDocument doc;
    std::string err;
    require(AppearancesCodec::loadFromFile(appPath, doc, err), "AppearancesCodec failed: " + err);
    require(doc.objects.size() == 2 && doc.outfits.size() == 1, "Appearances counts mismatch");
    require(doc.specialMeaningAppearanceIds && doc.specialMeaningAppearanceIds->goldCoinId == 3031u,
            "SpecialMeaningIds mismatch");

    std::vector<std::string> warnings;
    const DatResult dat = ProtobufToDatConverter::convert(doc, &warnings);
    require(dat.success && dat.items.size() == 2 && dat.outfits.size() == 1, "ProtobufToDatConverter failed");

    const auto& it = dat.items[0];
    require(it.id == 100 && it.name == "magic grass", "Converted item id/name mismatch");
    require(it.has_market_data && it.market_category == 0u && it.market_name == "magic grass",
            "Missing Protobuf market category must default to 0 (None), never Armors (1)");
    require(dat.items[1].has_market_data && dat.items[1].market_category == 13u &&
            dat.items[1].market_name == "dragon shield",
            "Explicit Protobuf market category/name mismatch");
    require(it.is_ground && it.ground_speed == 120 && it.is_ground_border, "Converted bank/clip mismatch");
    require(it.is_stackable && it.usable && it.is_pickupable, "Converted cumulative/usable/take mismatch");
    require(it.is_writable && it.max_text_length == 128, "Converted write mismatch");
    require(it.has_light && it.light_level == 7 && it.light_color == 215, "Converted light mismatch");
    require(it.has_offset && it.offset_x == -4 && it.offset_y == 8, "Converted shift mismatch");
    require(it.has_elevation && it.elevation == 16 && it.minimap_color == 42, "Converted height/automap mismatch");
    require(it.has_animation_data && it.frame_durations.size() == 2 && it.total_duration == 500,
            "Converted item animation mismatch");

    const auto& o = dat.outfits[0];
    require(o.has_frame_groups && o.idle_sprite_ids == std::vector<uint32_t>{145u}, "Converted outfit idle mismatch");
    require(o.walk_sprite_ids == std::vector<uint32_t>({217u, 218u}), "Converted outfit walk sprites mismatch");
    require(o.walk_frame_durations.size() == 2 && o.walk_total_duration == 210, "Converted outfit walk durations mismatch");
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

void testConditionalTesty1525() {
    const fs::path testyDir = resolveTestyDir();
    const fs::path clientAssets = testyDir / "tibia-client-15.25.0a00a0" / "assets";
    const fs::path catalogPath = clientAssets / "catalog-content.json";
    if (!fs::exists(catalogPath)) {
        std::cout << "[ProtobufAssetsTests] Skipping Testy 15.25 check (catalog not found)\n";
        return;
    }

    std::string err;
    auto store = ProtobufSpriteStore::createFromCatalogFile(catalogPath, err);
    require(store != nullptr, "Testy ProtobufSpriteStore failed: " + err);
    require(store->sheetCount() == 4927,
            "Expected 4927 sheets in Testy 15.25, got " + std::to_string(store->sheetCount()));

    const auto appRel = store->catalogDocument().appearancesFile();
    require(appRel.has_value(), "Testy catalog missing appearances file");
    ProtobufAppearancesDocument appDoc;
    require(AppearancesCodec::loadFromFile(clientAssets / *appRel, appDoc, err),
            "Testy AppearancesCodec failed: " + err);
    require(appDoc.objects.size() == 42107,
            "Expected 42107 objects, got " + std::to_string(appDoc.objects.size()));
    require(appDoc.outfits.size() == 1443,
            "Expected 1443 outfits, got " + std::to_string(appDoc.outfits.size()));

    std::vector<std::string> warnings;
    const DatResult conv = ProtobufToDatConverter::convert(appDoc, &warnings);
    require(conv.success && !conv.items.empty() && !conv.outfits.empty(),
            "Testy ProtobufToDatConverter failed");

    // Decode sample sprites of type 0 (32x32), 1 (32x64), 2 (64x32), 3 (64x64)
    std::array<bool, 4> testedType{false, false, false, false};
    for (const auto& sheet : store->sheets()) {
        if (sheet.spriteType < 4 && !testedType[sheet.spriteType]) {
            const uint32_t sampleId = (sheet.firstSpriteId == 0u && sheet.lastSpriteId >= 1u)
                ? 1u : sheet.firstSpriteId;
            if (sampleId == 0u) {
                continue;
            }
            const auto dims = store->getSpriteDimensions(sampleId);
            const auto decoded = store->loadDecodedSprite(sampleId);
            require(decoded.has_value() && decoded->valid(),
                    "Failed to decode Testy sprite type " + std::to_string(sheet.spriteType) +
                    " (spriteId=" + std::to_string(sampleId) + ", file=" + sheet.file + ")");
            require(decoded->width == dims.first && decoded->height == dims.second,
                    "Testy sprite dimension mismatch");
            testedType[sheet.spriteType] = true;
            std::cout << "[Testy 15.25] spriteType=" << static_cast<int>(sheet.spriteType)
                      << " spriteId=" << sampleId
                      << " dims=" << decoded->width << "x" << decoded->height << "\n";
        }
    }
    require(testedType[0] && testedType[1] && testedType[2] && testedType[3],
            "Did not find all 4 sprite types (0..3) in Testy 15.25");
    std::cout << "[Testy 15.25] sheets=" << store->sheetCount()
              << " objects=" << appDoc.objects.size()
              << " outfits=" << appDoc.outfits.size()
              << " convertedItems=" << conv.items.size()
              << " convertedOutfits=" << conv.outfits.size()
              << " warnings=" << warnings.size() << "\n";
}

} // namespace

int main() {
    try {
        TempDirGuard tmp("tme-protobuf-assets-tests");
        testCatalogAndSpriteStore(tmp.path);
        testProtobufSpriteStoreUncachedAndThreadLocalSafety(tmp.path);
        testAppearancesAndConverter(tmp.path);
        testConditionalTesty1525();
        std::cout << "ProtobufAssetsTests PASSED\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "ProtobufAssetsTests FAILED: " << e.what() << "\n";
        return 1;
    }
}
