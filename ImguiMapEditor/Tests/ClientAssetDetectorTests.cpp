#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushRegistry.h"
#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "IO/Protobuf/CatalogContentCodec.h"
#include "IO/Protobuf/CipBmpLzma.h"
#include "IO/Readers/DatReaderFactory.h"
#include "Services/ClientAssetDetector.h"
#include "Services/ClientDataService.h"
#include "Services/ClientSignatureDetector.h"
#include "Services/ClientVersionPersistence.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/RecentLocationsService.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include <lzma.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor::Domain;
using namespace MapEditor::IO;
using namespace MapEditor::Services;
using MapEditor::AppLogic::MapOperationHandler;
using MapEditor::AppLogic::MapTabManager;
using MapEditor::Brushes::BrushRegistry;

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error(msg);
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
    void u16(uint16_t v) { u8(static_cast<uint8_t>(v & 0xFFu)); u8(static_cast<uint8_t>((v >> 8u) & 0xFFu)); }
    void u32(uint32_t v) { for (int i = 0; i < 4; ++i) u8(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu)); }
    void u64(uint64_t v) { for (int i = 0; i < 8; ++i) u8(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu)); }
    void writeFile(const fs::path& p) const {
        fs::create_directories(p.parent_path());
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        require(f.is_open(), "Failed to create: " + p.string());
        f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        require(f.good(), "Failed to write: " + p.string());
    }
};

void writeTextFile(const fs::path& p, const std::string& text) {
    ByteWriter w;
    w.data.assign(text.begin(), text.end());
    w.writeFile(p);
}

void writeGen6Dat(const fs::path& path, uint32_t sig, uint32_t sprite_id) {
    ByteWriter w;
    w.u32(sig); w.u16(100); w.u16(1); w.u16(0); w.u16(0);
    w.u8(0x10); w.u8(0xFE); w.u8(0xFF);
    for (int i = 0; i < 6; ++i) w.u8(1);
    w.u8(2); w.u8(1); w.u32(2); w.u8(0);
    w.u32(100); w.u32(150); w.u32(100); w.u32(150);
    w.u32(sprite_id); w.u32(sprite_id + 1u);
    w.u8(0xFF); w.u8(2);
    for (uint8_t gt = 0; gt < 2; ++gt) {
        w.u8(gt);
        for (int i = 0; i < 6; ++i) w.u8(1);
        w.u8(1); w.u32(sprite_id);
    }
    w.writeFile(path);
}

void writeExtendedSpr(const fs::path& path, uint32_t sig, bool include_large_rle) {
    ByteWriter w;
    w.u32(sig); w.u32(2u); w.u32(16u); w.u32(0u);
    w.u8(0xFF); w.u8(0x00); w.u8(0xFF);
    w.u16(8u);
    w.u16(include_large_rle ? 1500u : 2u);
    w.u16(1u);
    w.u8(10); w.u8(20); w.u8(30); w.u8(255);
    w.writeFile(path);
}

void writeBmp384SheetLzma(const fs::path& path, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    constexpr int W = CipBmpLzma::kSheetDimension;
    constexpr uint32_t pixelOffset = 54u, imgSize = static_cast<uint32_t>(W * W * 4);
    ByteWriter bmp;
    bmp.u8('B'); bmp.u8('M'); bmp.u32(pixelOffset + imgSize); bmp.u32(0); bmp.u32(pixelOffset);
    bmp.u32(40u); bmp.u32(static_cast<uint32_t>(W)); bmp.u32(static_cast<uint32_t>(-W));
    bmp.u16(1u); bmp.u16(32u); bmp.u32(0u); bmp.u32(imgSize);
    for (int i = 0; i < 4; ++i) bmp.u32(0u);
    bmp.data.resize(pixelOffset + imgSize, 0u);
    for (int i = 0; i < W * W; ++i) {
        const size_t idx = pixelOffset + static_cast<size_t>(i) * 4u;
        bmp.data[idx + 0] = b; bmp.data[idx + 1] = g; bmp.data[idx + 2] = r; bmp.data[idx + 3] = a;
    }

    lzma_options_lzma opt{};
    require(!lzma_lzma_preset(&opt, LZMA_PRESET_DEFAULT), "lzma_lzma_preset failed");
    opt.dict_size = 65536u;
    const lzma_filter filters[2]{{LZMA_FILTER_LZMA1, &opt}, {LZMA_VLI_UNKNOWN, nullptr}};
    lzma_stream strm = LZMA_STREAM_INIT;
    require(lzma_raw_encoder(&strm, filters) == LZMA_OK, "lzma_raw_encoder failed");
    std::vector<uint8_t> raw;
    strm.next_in = bmp.data.data();
    strm.avail_in = bmp.data.size();
    std::array<uint8_t, 65536> outBuf{};
    lzma_ret ret = LZMA_OK;
    do {
        strm.next_out = outBuf.data();
        strm.avail_out = outBuf.size();
        ret = lzma_code(&strm, LZMA_FINISH);
        require(ret == LZMA_OK || ret == LZMA_STREAM_END, "lzma_code failed");
        raw.insert(raw.end(), outBuf.data(), outBuf.data() + (outBuf.size() - strm.avail_out));
    } while (ret != LZMA_STREAM_END);
    lzma_end(&strm);

    ByteWriter out;
    out.u8(0);
    for (uint8_t magic : CipBmpLzma::kCipMagic) out.u8(magic);
    uint64_t v = bmp.data.size();
    while (v >= 0x80u) { out.u8(static_cast<uint8_t>((v & 0x7Fu) | 0x80u)); v >>= 7u; }
    out.u8(static_cast<uint8_t>(v));
    out.u8(static_cast<uint8_t>((opt.pb * 5u + opt.lp) * 9u + opt.lc));
    out.u32(opt.dict_size);
    out.u64(bmp.data.size());
    out.data.insert(out.data.end(), raw.begin(), raw.end());
    out.writeFile(path);
}

struct PbEncoder {
    std::vector<uint8_t> buf;
    void varint(uint64_t v) {
        while (v >= 0x80u) { buf.push_back(static_cast<uint8_t>((v & 0x7Fu) | 0x80u)); v >>= 7u; }
        buf.push_back(static_cast<uint8_t>(v));
    }
    void tagVarint(uint32_t f, uint64_t v) { varint((uint64_t(f) << 3u) | 0u); varint(v); }
    void tagBytes(uint32_t f, const std::vector<uint8_t>& b) {
        varint((uint64_t(f) << 3u) | 2u); varint(b.size()); buf.insert(buf.end(), b.begin(), b.end());
    }
    void tagString(uint32_t f, const std::string& s) {
        varint((uint64_t(f) << 3u) | 2u); varint(s.size()); buf.insert(buf.end(), s.begin(), s.end());
    }
};

void buildSyntheticProtobufClient(const fs::path& root) {
    const fs::path assets = root / "assets";
    writeBmp384SheetLzma(assets / "sheet0.bmp.lzma", 10, 20, 30, 255);
    writeBmp384SheetLzma(assets / "sheet1.bmp.lzma", 40, 80, 120, 255);
    writeTextFile(assets / "catalog-content.json", R"([
        {"type":"appearances","file":"appearances-1234.dat"},
        {"type":"sprite","file":"sheet0.bmp.lzma","spritetype":0,"firstspriteid":1,"lastspriteid":144,"area":1},
        {"type":"sprite","file":"sheet1.bmp.lzma","spritetype":3,"firstspriteid":145,"lastspriteid":180,"area":1}
    ])");

    auto makeObj = [](uint32_t id, uint32_t sprite_id, const std::string& name) {
        PbEncoder si, fg, bank, flags, obj;
        si.tagVarint(1, 1); si.tagVarint(2, 1); si.tagVarint(3, 1); si.tagVarint(4, 1); si.tagVarint(5, sprite_id);
        fg.tagVarint(1, 2); fg.tagBytes(3, si.buf);
        bank.tagVarint(1, 120); flags.tagBytes(1, bank.buf);
        obj.tagVarint(1, id); obj.tagBytes(2, fg.buf); obj.tagBytes(3, flags.buf); obj.tagString(4, name);
        return obj.buf;
    };

    PbEncoder siO, fgO, outfit, rootPb;
    siO.tagVarint(5, 145); fgO.tagVarint(1, 0); fgO.tagBytes(3, siO.buf);
    outfit.tagVarint(1, 1); outfit.tagBytes(2, fgO.buf);
    rootPb.tagBytes(1, makeObj(100, 1, "magic grass"));
    rootPb.tagBytes(1, makeObj(101, 145, "big statue"));
    rootPb.tagBytes(2, outfit.buf);

    ByteWriter appW;
    appW.data = std::move(rootPb.buf);
    appW.writeFile(assets / "appearances-1234.dat");
}

void testClientVersionAndMapOpValidation(const fs::path& tmp, const fs::path& protoDir, const fs::path& legacyDir) {
    ClientVersion protoCv(1, 1525, "15.25", 4);
    protoCv.setDataSource(ItemDataSource::Protobuf);
    protoCv.setClientPath(protoDir);
    protoCv.setMetadataFile("assets/catalog-content.json");
    protoCv.setSpritesFile("assets/catalog-content.json");
    require(protoCv.getDatPath() == protoDir / "assets" / "catalog-content.json", "getDatPath mismatch");
    require(protoCv.getSprPath() == protoDir / "assets" / "catalog-content.json", "getSprPath mismatch");
    require(protoCv.getCatalogPath() == protoDir / "assets" / "catalog-content.json", "getCatalogPath mismatch");
    require(protoCv.hasValidPaths() && protoCv.validateFiles(), "Protobuf path validation should pass");

    ClientVersion autoProto = protoCv;
    autoProto.setMetadataFile(""); autoProto.setSpritesFile("");
    require(autoProto.getCatalogPath() == protoDir / "assets" / "catalog-content.json", "Auto getCatalogPath mismatch");

    const fs::path brokenProtoDir = tmp / "broken_proto";
    writeTextFile(brokenProtoDir / "assets" / "catalog-content.json", "[]");
    ClientVersion brokenProto(2, 1525, "BrokenProto", 4);
    brokenProto.setDataSource(ItemDataSource::Protobuf);
    brokenProto.setClientPath(brokenProtoDir);
    brokenProto.setMetadataFile("assets/catalog-content.json");
    brokenProto.setSpritesFile("assets/catalog-content.json");
    require(brokenProto.hasValidPaths() && !brokenProto.validateFiles(), "Missing appearances-*.dat must fail");

    ClientVersion legacyCv(3, 1098, "10.98", 57);
    legacyCv.setDataSource(ItemDataSource::DAT);
    legacyCv.setClientPath(legacyDir);
    legacyCv.setMetadataFile("Tibia.dat");
    legacyCv.setSpritesFile("Tibia.spr");
    require(legacyCv.getDatPath() == legacyDir / "Tibia.dat" && legacyCv.getSprPath() == legacyDir / "Tibia.spr",
            "Legacy relative path resolution mismatch");
    require(legacyCv.hasValidPaths() && legacyCv.validateFiles(), "Legacy DAT validateFiles should pass");

    ConfigService cfg;
    ClientVersionRegistry reg;
    reg.addClient(brokenProto);
    RecentLocationsService recent;
    ViewSettings view;
    MapTabManager tabs;
    BrushRegistry brushes;
    TilesetService tilesets(brushes);
    MapOperationHandler handler(cfg, reg, recent, view, tabs, brushes, tilesets);

    {
        std::ostringstream logStream;
        auto sink = std::make_shared<spdlog::sinks::ostream_sink_st>(logStream);
        auto logger = spdlog::default_logger();
        logger->sinks().push_back(sink);
        struct SinkGuard {
            std::shared_ptr<spdlog::logger> log;
            std::shared_ptr<spdlog::sinks::sink> s;
            ~SinkGuard() {
                auto& sinks = log->sinks();
                sinks.erase(std::remove(sinks.begin(), sinks.end(), s), sinks.end());
            }
        } guard{logger, sink};

        handler.handleOpenRecentMap(tmp / "nonexistent.otbm", 2);
        require(logStream.str().find("appearances-*.dat") != std::string::npos,
                "MapOperationHandler should report missing appearances-*.dat");
    }
    require(MapOperationHandler::formatMissingClientReason(&brokenProto, 2, {})
                .find("appearances-*.dat") != std::string::npos,
            "formatMissingClientReason should report missing appearances-*.dat");

    // Locked product rule (C-193): explicit custom items.otb/items.srv paths must
    // never be masked by a same-named file present in bundled data/.
    const fs::path bundledDataRoot = tmp / "bundled_data_c193";
    writeTextFile(bundledDataRoot / "items.otb", "bundled-otb");
    writeTextFile(bundledDataRoot / "items.srv", "bundled-srv");

    ClientVersion customOtbCv(4, 1098, "CustomOtb", 57);
    customOtbCv.setDataSource(ItemDataSource::OTB);
    customOtbCv.setClientPath(legacyDir);
    customOtbCv.setMetadataFile("Tibia.dat");
    customOtbCv.setSpritesFile("Tibia.spr");
    customOtbCv.setCustomItemsDbPath(tmp / "missing_custom" / "items.otb");
    const std::string otbReason =
        MapOperationHandler::formatMissingClientReason(&customOtbCv, 4, bundledDataRoot);
    require(otbReason.find("items.otb") != std::string::npos,
            "Missing custom items.otb must be reported explicitly even when bundled data/items.otb exists");

    ClientVersion customSrvCv(5, 770, "CustomSrv", 1);
    customSrvCv.setDataSource(ItemDataSource::SRV);
    customSrvCv.setClientPath(legacyDir);
    customSrvCv.setMetadataFile("Tibia.dat");
    customSrvCv.setSpritesFile("Tibia.spr");
    customSrvCv.setCustomItemsDbPath(tmp / "missing_custom" / "items.srv");
    const std::string srvReason =
        MapOperationHandler::formatMissingClientReason(&customSrvCv, 5, bundledDataRoot);
    require(srvReason.find("items.srv") != std::string::npos,
            "Missing custom items.srv must be reported explicitly even when bundled data/items.srv exists");
}

void testClientAssetDetector(const fs::path& protoDir, const fs::path& legacyDir) {
    const auto lDet = ClientAssetDetector::detectDetailed(legacyDir, "", "", {});
    require(lDet.detected_source == ItemDataSource::DAT && !lDet.is_encrypted_enc3 && lDet.fatal_error.empty(),
            "Legacy detector source/fatal mismatch");
    require(lDet.base.dat_signature == 0x66667777u && lDet.base.spr_signature == 0x88889999u, "Sig mismatch");
    require(lDet.base.dat_format == DatFormat::Format1057 && lDet.base.extended == true &&
                lDet.base.frame_durations == true && lDet.base.frame_groups == true &&
                lDet.base.transparency == true, "Legacy Gen6 flags/transparency mismatch");
    require(lDet.sprite_count == 2u && lDet.object_count == 1u && lDet.outfit_count == 1u,
            "Legacy sprite/object/outfit counts mismatch");

    const auto pDet = ClientAssetDetector::detectDetailed(protoDir, "", "", {});
    require(pDet.detected_source == ItemDataSource::Protobuf && !pDet.is_encrypted_enc3 && pDet.fatal_error.empty(),
            "Protobuf detected_source/fatal mismatch");
    require(pDet.sprite_sheet_count == 2 && pDet.object_count == 2 && pDet.outfit_count == 1 &&
                pDet.sprite_count == 180u, "Protobuf counts mismatch");
    require(pDet.base.sprites_file_name == "assets/catalog-content.json" &&
                pDet.base.transparency == true && pDet.base.extended == true, "Protobuf path/flags mismatch");

    // C-074: Single Version->DatFormat SSoT (versions 1001..1009 must map to Format96 and never throw)
    for (uint32_t v = 1001u; v <= 1009u; ++v) {
        require(datFormatForVersion(v) == DatFormat::Format96, "1001..1009 must map to Format96");
        auto r = DatReaderFactory::create(v);
        require(r != nullptr && r->usesExtendedSprites() && !r->hasFrameDurations() && !r->hasFrameGroups(),
                "DatReaderFactory::create(1001..1009) must match Format96 without throwing");
    }
    {
        auto r86 = DatReaderFactory::createForFormat(DatFormat::Format86, 1098u);
        auto r96 = DatReaderFactory::createForFormat(DatFormat::Format96, 860u);
        auto r1057 = DatReaderFactory::createForFormat(DatFormat::Format1057, 860u);
        require(r86 && !r86->usesExtendedSprites(), "createForFormat(Format86) must not use extended sprites");
        require(r96 && r96->usesExtendedSprites() && !r96->hasFrameDurations(), "createForFormat(Format96) mismatch");
        require(r1057 && r1057->usesExtendedSprites() && r1057->hasFrameDurations() && r1057->hasFrameGroups(),
                "createForFormat(Format1057) mismatch");
    }

    // C-073: CatalogContentCodec resolves JSON \uXXXX escapes properly (nlohmann::json SSoT)
    const fs::path escDir = protoDir.parent_path() / "proto_unicode_escape";
    writeTextFile(escDir / "assets" / "catalog-content.json",
                  R"([{"type":"appearances","file":"appearances-\u0031\u0032\u0033\u0034.dat"}])");
    writeTextFile(escDir / "assets" / "appearances-1234.dat", "stub");
    ClientVersion escCv(9, 1525, "EscProto", 4);
    escCv.setDataSource(ItemDataSource::Protobuf);
    escCv.setClientPath(escDir);
    const fs::path resolvedApp = CatalogContentCodec::resolveAppearancesPath(escCv);
    require(resolvedApp == (escDir / "assets" / "appearances-1234.dat").lexically_normal(),
            "CatalogContentCodec::resolveAppearancesPath must decode \\uXXXX JSON escapes");
}

void testClientSignatureDetector(const fs::path& legacyDir) {
    auto makeCv = [](uint32_t idx, uint32_t ver, uint32_t otb, uint32_t maj, uint32_t d, uint32_t s, bool def) {
        ClientVersion cv(idx, ver, std::to_string(ver), otb);
        cv.setOtbMajor(maj); cv.setDatSignature(d); cv.setSprSignature(s); cv.setDefault(def);
        return cv;
    };
    std::map<uint32_t, ClientVersion> versions{
        {1, makeCv(1, 740, 1, 1, 0x11111111u, 0x22222222u, true)},
        {2, makeCv(2, 1098, 57, 3, 0x33333333u, 0x44444444u, false)},
        {3, makeCv(3, 1057, 56, 3, 0x66667777u, 0x99999999u, false)},
        {4, makeCv(4, 1058, 56, 3, 0x66667777u, 0x88889999u, false)},
    };

    const auto ranked = ClientSignatureDetector::rankMatches(0x66667777u, 0x88889999u, versions, 57, 3, true);
    require(ranked.size() == 4, "Expected 4 ranked matches");
    require(ranked[0].client->getIndex() == 4 && ranked[0].isExactPairMatch(), "Rank 0 must be exact DAT+SPR");
    require(ranked[1].client->getIndex() == 3 && ranked[1].isSingleSignatureMatch(), "Rank 1 must be single sig");
    require(ranked[2].client->getIndex() == 2 && ranked[2].matched_otb_version, "Rank 2 must be OTB match");
    require(ranked[3].client->getIndex() == 1 && ranked[3].is_default, "Rank 3 must be default fallback");

    const auto* best = ClientSignatureDetector::detectBestProfile(legacyDir, versions, 57, 3, true);
    require(best && best->getIndex() == 4, "detectBestProfile should pick exact pair");
    require(ClientSignatureDetector::detectFromFolder(legacyDir, versions) == 1058u, "detectFromFolder mismatch");

    const fs::path emptyDir = legacyDir.parent_path() / "empty_sig_dir";
    fs::create_directories(emptyDir);
    require(ClientSignatureDetector::detectBestProfile(emptyDir, versions, 0, 0, false) == nullptr, "No fallback mismatch");
    const auto* fallback = ClientSignatureDetector::detectBestProfile(emptyDir, versions, 0, 0, true);
    require(fallback && fallback->getIndex() == 1, "Default fallback mismatch");
}

void testRegistryAndPersistence(const fs::path& tmp) {
#ifdef CLIENT_DETECTOR_SOURCE_DIR
    const auto templates = ClientVersionPersistence::loadTemplatesFromToml(
        fs::path(CLIENT_DETECTOR_SOURCE_DIR) / "clients_templates.toml");
    require(templates.size() >= 139u, "Failed to load clients_templates.toml");
    bool saw855 = false, saw1330 = false, saw1525 = false;
    for (const auto& t : templates) {
        if (t.version == 855 && t.name == "8.55") {
            require(t.dat_format == DatFormat::Format86, "8.55 template must have DatFormat::Format86");
            saw855 = true;
        }
        if (t.version == 1330 || t.version == 1525) {
            require(t.data_source == ItemDataSource::Protobuf, "13.30+/15.25 template must be Protobuf");
            require(std::find(t.otbm_versions.begin(), t.otbm_versions.end(), 4u) != t.otbm_versions.end(),
                    "13.30+/15.25 template otbmVersions must include 4 (OTBM 5)");
            saw1330 |= (t.version == 1330);
            saw1525 |= (t.version == 1525);
        }
    }
    require(saw855 && saw1330 && saw1525, "Missing 8.55/13.30/15.25 template in clients_templates.toml");
#endif

    ClientVersionRegistry reg;
    ClientVersion c1(1, 1098, "10.98", 57);
    c1.setDataSource(ItemDataSource::OTB);
    c1.setMapVersionsSupported({1, 2, 3});
    c1.setDefault(true);

    ClientVersion c2(2, 1525, "15.25", 4);
    c2.setDataSource(ItemDataSource::Protobuf);
    c2.setDatFormat(DatFormat::Format1057);
    c2.setMapVersionsSupported({0, 1, 2, 3, 4});
    c2.setMetadataFile("assets/catalog-content.json");
    c2.setSpritesFile("assets/catalog-content.json");

    require(reg.addClient(c1) && reg.addClient(c2), "addClient failed");
    require(reg.getDefaultVersion() == 1, "Initial default mismatch");
    reg.setDefaultVersion(2);
    require(reg.getDefaultVersion() == 2 && !reg.getVersion(1)->isDefault() && reg.getVersion(2)->isDefault(),
            "Single-default invariant violated");

    const fs::path savedPath = tmp / "clients_saved.toml";
    require(ClientVersionPersistence::saveToToml(savedPath, reg.getVersionsMap(), reg.getDefaultVersion()),
            "saveToToml failed");
    const auto [loadedMap, loadedDefault] = ClientVersionPersistence::loadFromToml(savedPath);
    require(loadedDefault == 2 && loadedMap.size() == 2, "Loaded default/count mismatch");
    const auto& lc2 = loadedMap.at(2);
    require(lc2.isDefault() && !loadedMap.at(1).isDefault(), "Round-trip isDefault mismatch");
    require(lc2.getDataSource() == ItemDataSource::Protobuf && lc2.getDatFormat() == DatFormat::Format1057,
            "Round-trip dataSource/datFormat mismatch");
    require(lc2.getMapVersionsSupported() == std::vector<uint32_t>({0, 1, 2, 3, 4}),
            "Round-trip OTBM versions 0..4 mismatch");
}

void testClientDataService(const fs::path& protoDir, const fs::path& legacyDir) {
    ClientVersion wrongSigCv(1, 1057, "10.57", 56);
    wrongSigCv.setDataSource(ItemDataSource::DAT);
    wrongSigCv.setDatFormat(DatFormat::Format1057);
    wrongSigCv.setClientPath(legacyDir);
    wrongSigCv.setMetadataFile("Tibia.dat");
    wrongSigCv.setSpritesFile("Tibia.spr");
    wrongSigCv.setDatSignature(0xDEADBEEFu);
    wrongSigCv.setSprSignature(0xCAFEBABEu);
    wrongSigCv.setExtended(true); wrongSigCv.setFrameDurations(true);
    wrongSigCv.setFrameGroups(true); wrongSigCv.setTransparent(true);

    ClientDataService ds;
    require(!ds.load(legacyDir, {}, wrongSigCv, ItemDataSource::DAT, nullptr, false).success,
            "Expected signature mismatch to fail");
    const auto okRes = ds.load(legacyDir, {}, wrongSigCv, ItemDataSource::DAT, nullptr, true);
    require(okRes.success && ds.getSpriteSource() != nullptr && ds.getItemTypeByServerId(100) != nullptr,
            "ignore_signatures=true should succeed: " + okRes.error);

    ClientVersion protoCv(2, 1525, "15.25", 4);
    protoCv.setDataSource(ItemDataSource::Protobuf);
    protoCv.setClientPath(protoDir);
    protoCv.setMetadataFile("assets/catalog-content.json");
    protoCv.setSpritesFile("assets/catalog-content.json");

    const auto pRes = ds.load(protoDir, {}, protoCv, ItemDataSource::Protobuf);
    require(pRes.success && ds.getSpriteReader() == nullptr && ds.getSpriteSource() != nullptr,
            "Protobuf ClientDataService::load failed: " + pRes.error);
    require(ds.getItemTypeByServerId(100) != nullptr && ds.getItemTypeByServerId(101) != nullptr &&
            ds.getOutfitData(1) != nullptr, "Protobuf item/outfit lookup failed");

    const auto bigSprite = ds.getSpriteSource()->loadDecodedSprite(145);
    require(bigSprite.has_value() && bigSprite->valid() && bigSprite->width == 64 && bigSprite->height == 64 &&
            bigSprite->rgba_data[0] == 40 && bigSprite->rgba_data[1] == 80 && bigSprite->rgba_data[2] == 120,
            "Protobuf ISpriteSource failed to decode 64x64 sprite 145");
}

fs::path resolveTestyDir() {
    fs::path testyDir = "C:/Users/karol/OneDrive/Desktop/Testy";
#ifdef _WIN32
    char* raw = nullptr; size_t len = 0;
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

void testConditionalTesty() {
    const fs::path testyDir = resolveTestyDir();
    if (!fs::exists(testyDir)) {
        std::cout << "[ClientAssetDetectorTests] Skipping Testy check (directory not found)\n";
        return;
    }

    const fs::path dir1525 = testyDir / "tibia-client-15.25.0a00a0";
    if (fs::exists(dir1525 / "assets" / "catalog-content.json")) {
        const auto det = ClientAssetDetector::detectDetailed(dir1525, "", "", {});
        require(det.detected_source == ItemDataSource::Protobuf && det.sprite_sheet_count == 4927 &&
                det.object_count == 42107 && det.outfit_count == 1443,
                "Testy 15.25 ClientAssetDetector counts mismatch");

        ClientVersion cv1525(1, 1525, "15.25", 4);
        cv1525.setDataSource(ItemDataSource::Protobuf);
        cv1525.setClientPath(dir1525);
        cv1525.setMetadataFile("assets/catalog-content.json");
        cv1525.setSpritesFile("assets/catalog-content.json");
        require(cv1525.validateFiles(), "Testy 15.25 validateFiles failed");

        ClientDataService ds;
        const auto res = ds.load(dir1525, {}, cv1525, ItemDataSource::Protobuf);
        require(res.success && ds.getSpriteSource() != nullptr, "Testy 15.25 load failed: " + res.error);
        std::cout << "[Testy 15.25] sheets=" << det.sprite_sheet_count
                  << " objects=" << det.object_count << " outfits=" << det.outfit_count << "\n";
    }

    struct LegacyCase { const char* folder; uint32_t ver; DatFormat fmt; bool ext; bool dur; bool grp; };
    const std::array<LegacyCase, 4> legacyCases{{
        {"Tibia740", 740, DatFormat::Format74, false, false, false},
        {"Tibia800", 800, DatFormat::Format78, false, false, false},
        {"Tibia860", 860, DatFormat::Format86, false, false, false},
        {"Tibia1098", 1098, DatFormat::Format1057, true, true, true},
    }};
    for (const auto& lc : legacyCases) {
        const fs::path dir = testyDir / lc.folder;
        if (!fs::exists(dir / "Tibia.dat") || !fs::exists(dir / "Tibia.spr")) continue;

        const uint32_t datSig = ClientSignatureDetector::readDatSignature(dir);
        const uint32_t sprSig = ClientSignatureDetector::readSprSignature(dir);
        require(datSig != 0 && sprSig != 0, std::string(lc.folder) + " signatures zero");

        ClientVersion cv(lc.ver, lc.ver, lc.folder, 0);
        cv.setDataSource(fs::exists(dir / "items.otb") ? ItemDataSource::OTB : ItemDataSource::DAT);
        cv.setClientPath(dir); cv.setMetadataFile("Tibia.dat"); cv.setSpritesFile("Tibia.spr");
        cv.setDatFormat(lc.fmt); cv.setDatSignature(datSig); cv.setSprSignature(sprSig);
        cv.setExtended(lc.ext); cv.setFrameDurations(lc.dur); cv.setFrameGroups(lc.grp);

        std::map<uint32_t, ClientVersion> vers{{lc.ver, cv}};
        const auto hints = ClientAssetDetector::buildHintSnapshot(vers, {});
        const auto det = ClientAssetDetector::detectDetailed(dir, "Tibia.dat", "Tibia.spr", hints);
        require(det.detected_source == ItemDataSource::DAT && det.base.dat_signature == datSig,
                std::string(lc.folder) + " ClientAssetDetector failed");
        const auto* best = ClientSignatureDetector::detectBestProfile(dir, vers);
        require(best && best->getVersion() == lc.ver, std::string(lc.folder) + " detectBestProfile failed");

        ClientDataService ds;
        const auto res = ds.load(dir, dir / "items.otb", cv, cv.getDataSource());
        require(res.success && ds.getSpriteSource() != nullptr,
                std::string(lc.folder) + " ClientDataService::load failed: " + res.error);
        std::cout << "[Testy " << lc.folder << "] items=" << res.item_count
                  << " sprites=" << res.sprite_count << "\n";
    }
}

} // namespace

int main() {
    try {
        TempDirGuard tmp("tme-client-asset-detector-tests");
        const fs::path protoDir = tmp.path / "proto_client";
        const fs::path legacyDir = tmp.path / "legacy_client";
        buildSyntheticProtobufClient(protoDir);
        writeGen6Dat(legacyDir / "Tibia.dat", 0x66667777u, 1u);
        writeExtendedSpr(legacyDir / "Tibia.spr", 0x88889999u, true);

        testClientVersionAndMapOpValidation(tmp.path, protoDir, legacyDir);
        testClientAssetDetector(protoDir, legacyDir);
        testClientSignatureDetector(legacyDir);
        testRegistryAndPersistence(tmp.path);
        testClientDataService(protoDir, legacyDir);
        testConditionalTesty();
        std::cout << "ClientAssetDetectorTests PASSED\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "ClientAssetDetectorTests FAILED: " << e.what() << "\n";
        return 1;
    }
}
