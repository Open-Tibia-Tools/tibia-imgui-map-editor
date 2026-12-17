#include "IO/OtbReader.h"
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor::IO;
using MapEditor::Domain::ItemFlag;
using MapEditor::Domain::ItemGroup;
using MapEditor::Domain::hasFlag;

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

struct OtbBuilder {
    std::vector<uint8_t> out;

    void writeHeader() {
        out.push_back('O');
        out.push_back('T');
        out.push_back('B');
        out.push_back('I');
    }

    void beginNode(uint8_t type) {
        out.push_back(0xFEu);
        out.push_back(type);
    }

    void endNode() {
        out.push_back(0xFFu);
    }

    void writeEscapedByte(uint8_t b) {
        if (b == 0xFDu || b == 0xFEu || b == 0xFFu) {
            out.push_back(0xFDu);
        }
        out.push_back(b);
    }

    void writeEscapedBytes(const uint8_t* ptr, size_t len) {
        for (size_t i = 0; i < len; ++i) {
            writeEscapedByte(ptr[i]);
        }
    }

    void writeU8(uint8_t v) { writeEscapedByte(v); }

    void writeU16(uint16_t v) {
        const uint8_t b[2]{static_cast<uint8_t>(v & 0xFFu), static_cast<uint8_t>((v >> 8u) & 0xFFu)};
        writeEscapedBytes(b, 2);
    }

    void writeU32(uint32_t v) {
        const uint8_t b[4]{
            static_cast<uint8_t>(v & 0xFFu),
            static_cast<uint8_t>((v >> 8u) & 0xFFu),
            static_cast<uint8_t>((v >> 16u) & 0xFFu),
            static_cast<uint8_t>((v >> 24u) & 0xFFu),
        };
        writeEscapedBytes(b, 4);
    }

    void writeAttrBytes(uint8_t attr, const std::vector<uint8_t>& payload) {
        writeU8(attr);
        writeU16(static_cast<uint16_t>(payload.size()));
        writeEscapedBytes(payload.data(), payload.size());
    }

    void writeAttrU8(uint8_t attr, uint8_t v) {
        writeAttrBytes(attr, {v});
    }

    void writeAttrU16(uint8_t attr, uint16_t v) {
        writeAttrBytes(attr, {static_cast<uint8_t>(v & 0xFFu), static_cast<uint8_t>((v >> 8u) & 0xFFu)});
    }

    void writeAttrU32(uint8_t attr, uint32_t v) {
        writeAttrBytes(attr, {
            static_cast<uint8_t>(v & 0xFFu),
            static_cast<uint8_t>((v >> 8u) & 0xFFu),
            static_cast<uint8_t>((v >> 16u) & 0xFFu),
            static_cast<uint8_t>((v >> 24u) & 0xFFu),
        });
    }

    void writeAttrString(uint8_t attr, const std::string& s) {
        writeAttrBytes(attr, std::vector<uint8_t>(s.begin(), s.end()));
    }

    void writeToFile(const fs::path& p) const {
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        require(f.is_open(), "Failed to open OTB output: " + p.string());
        f.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
        require(f.good(), "Failed to write OTB output: " + p.string());
    }
};

void testSyntheticOtbAttributes(const fs::path& dir) {
    OtbBuilder b;
    b.writeHeader();
    // Root node
    b.beginNode(0x00u);
    b.writeU32(0u); // unused root flags
    // Root version attribute (0x01), len = 140
    b.writeU8(0x01u);
    b.writeU16(140u);
    b.writeU32(3u);   // major
    b.writeU32(57u);  // minor
    b.writeU32(123u); // build
    std::array<uint8_t, 128> csd{};
    const std::string csdText = "TME-Test-CSD-10.98";
    std::memcpy(csd.data(), csdText.data(), csdText.size());
    b.writeEscapedBytes(csd.data(), csd.size());

    // Item 1: Name, Description, Light(0x24), MinimapColor(0x21), MaxReadChars(0x23),
    //         StackOrder(0x2B), Classification(0x2E), LookThrough, followed by Speed(0x14)
    b.beginNode(1u); // group = Ground
    b.writeU32(OtbFlags::Unpassable | OtbFlags::LookThrough | OtbFlags::StackOrder);
    b.writeAttrU16(0x10u, 101u);                // ServerId
    b.writeAttrU16(0x11u, 202u);                // ClientId
    b.writeAttrString(0x12u, "magic sword");    // Name (raw len bytes, NOT u16-prefixed)
    b.writeAttrString(0x13u, "a sharp blade");  // Description
    b.writeAttrBytes(0x24u, {5, 0, 215, 0});    // Light: u16 level=5, u16 color=215
    b.writeAttrU16(0x21u, 1234u);               // MinimapColor
    b.writeAttrU16(0x23u, 256u);                // MaxReadChars
    b.writeAttrU8(0x2Bu, 2u);                   // StackOrder
    b.writeAttrU8(0x2Eu, 4u);                   // Classification
    b.writeAttrU16(0x14u, 150u);                // Speed (must remain uncorrupted after Name/Desc)
    b.endNode();

    // Item 2: Light2(8B), SpriteHash(16B), Writeable3(0x2C), unknown attr(0x7F), TradeAs(0x2D)
    b.beginNode(9u); // group = Writeable
    b.writeU32(OtbFlags::Readable);
    b.writeAttrU16(0x10u, 102u);
    b.writeAttrU16(0x11u, 203u);
    b.writeAttrBytes(0x2Au, {7, 0, 0, 0, 180, 0, 0, 0}); // Light2 8B: u32 level=7, u32 color=180
    const std::vector<uint8_t> hash(16, 0xABu);
    b.writeAttrBytes(0x20u, hash);                       // SpriteHash 16B
    b.writeAttrBytes(0x2Cu, {0xE7, 0x03, 0x00, 0x02});   // Writeable3: readOnlyId=999, maxLen=512
    b.writeAttrBytes(0x7Fu, {1, 2, 3, 4, 5, 6});         // Unknown attribute (6B)
    b.writeAttrU16(0x2Du, 777u);                         // TradeAs (must survive unknown attr)
    b.endNode();

    // Item 3: Light2(4B), MaxReadWriteChars(0x22), Decay(0x1F), 32-bit ServerId/ClientId
    b.beginNode(0u); // group = None
    b.writeU32(0u);
    b.writeAttrU32(0x10u, 70000u);              // 32-bit ServerId
    b.writeAttrU32(0x11u, 70001u);              // 32-bit ClientId
    b.writeAttrBytes(0x2Au, {3, 0, 99, 0});     // Light2 4B: u16 level=3, u16 color=99
    b.writeAttrU16(0x22u, 128u);                // MaxReadWriteChars
    b.writeAttrBytes(0x1Fu, {10, 0, 20, 0});    // Decay
    b.endNode();

    b.endNode(); // root

    const fs::path otbPath = dir / "items.otb";
    b.writeToFile(otbPath);

    const OtbVersionInfo ver = OtbReader::readVersionInfo(otbPath);
    require(ver.valid, "readVersionInfo failed");
    require(ver.major_version == 3 && ver.minor_version == 57 && ver.build_number == 123,
            "OTB version numbers mismatch");
    require(ver.csd_version == csdText, "OTB csd_version mismatch: " + ver.csd_version);

    const OtbResult res = OtbReader::read(otbPath);
    require(res.success, "OtbReader::read failed: " + res.error);
    require(res.items.size() == 3, "Expected 3 OTB items");

    const auto& i1 = res.items[0];
    require(i1.server_id == 101 && i1.client_id == 202, "Item 1 IDs mismatch");
    require(i1.group == ItemGroup::Ground, "Item 1 group mismatch");
    require((i1.otb_flags & OtbFlags::LookThrough) != 0, "Item 1 LookThrough flag missing");
    require(hasFlag(i1.flags, ItemFlag::Unpassable) && hasFlag(i1.flags, ItemFlag::AlwaysOnBottom),
            "Item 1 flags mismatch");
    require(i1.name == "magic sword" && i1.description == "a sharp blade",
            "Item 1 Name/Description mismatch");
    require(i1.light_level == 5 && i1.light_color == 215, "Item 1 Light(0x24) mismatch");
    require(i1.minimap_color == 1234 && i1.maxTextLen == 256, "Item 1 MinimapColor/MaxReadChars mismatch");
    require(i1.top_order == 2 && i1.classification == 4 && i1.speed == 150,
            "Item 1 StackOrder/Classification/Speed mismatch (possible stream desync)");

    const auto& i2 = res.items[1];
    require(i2.server_id == 102 && i2.client_id == 203, "Item 2 IDs mismatch");
    require(i2.light_level == 7 && i2.light_color == 180, "Item 2 Light2(8B) mismatch");
    require(i2.sprite_hash.has_value() && (*i2.sprite_hash)[0] == 0xABu && (*i2.sprite_hash)[15] == 0xABu,
            "Item 2 SpriteHash mismatch");
    require(i2.maxTextLen == 512, "Item 2 Writeable3 maxTextLen mismatch");
    require(i2.wareId == 777, "Item 2 TradeAs corrupted after unknown attribute");

    const auto& i3 = res.items[2];
    require(i3.server_id == 70000u && i3.client_id == 70001u, "Item 3 32-bit IDs mismatch");
    require(i3.light_level == 3 && i3.light_color == 99, "Item 3 Light2(4B) mismatch");
    require(i3.maxTextLen == 128 && hasFlag(i3.flags, ItemFlag::Decays),
            "Item 3 MaxReadWriteChars/Decay mismatch");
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

void testConditionalTestyOtbs() {
    const fs::path testyDir = resolveTestyDir();
    if (!fs::exists(testyDir)) {
        std::cout << "[OtbReaderTests] Skipping Testy check (directory not found)\n";
        return;
    }

    const std::array<const char*, 4> folders{"Tibia740", "Tibia800", "Tibia860", "Tibia1098"};
    for (const char* folder : folders) {
        const fs::path otbPath = testyDir / folder / "items.otb";
        if (!fs::exists(otbPath)) {
            continue;
        }
        const OtbVersionInfo ver = OtbReader::readVersionInfo(otbPath);
        require(ver.valid, std::string(folder) + " items.otb version info invalid");
        const OtbResult res = OtbReader::read(otbPath);
        require(res.success && !res.items.empty(),
                std::string(folder) + " items.otb failed: " + res.error);
        std::cout << "[Testy] " << folder << " items.otb: ver=" << ver.major_version << "."
                  << ver.minor_version << "." << ver.build_number
                  << " csd=\"" << ver.csd_version << "\" items=" << res.items.size() << "\n";
    }
}

} // namespace

int main() {
    try {
        TempDirGuard tmp("tme-otb-reader-tests");
        testSyntheticOtbAttributes(tmp.path);
        testConditionalTestyOtbs();
        std::cout << "OtbReaderTests PASSED\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "OtbReaderTests FAILED: " << e.what() << "\n";
        return 1;
    }
}
