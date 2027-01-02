#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "IO/AtomicFile.h"
#include "IO/MapFormatDetector.h"
#include "IO/OtCreatureXmlReader.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/SidecarPathUtils.h"
#include "IO/Zones/CanaryZoneCodec.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientAssetDetector.h"
#include "Services/ClientConfig/ClientDraftStore.h"
#include "Services/ClientConfig/ClientFormMapper.h"
#include "Services/ClientConfig/ClientReadinessEvaluator.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionPersistence.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Map/MapSavingService.h"
#include "Services/Map/MapSidecarLoader.h"
#include "Services/Map/MinimapExportService.h"
#include "Services/StoragePaths.h"
#include "Tests/FeedbackTestSupport.h"
#include "Tests/TestTempDir.h"
#include "UI/Dialogs/Startup/RecentMapsPanel.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/PathUtf8.h"
#include "Utils/StringCopy.h"
#include "Tests/TestEntry.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace Utils = MapEditor::Utils;
using namespace MapEditor::Domain;
using namespace MapEditor::IO;
using namespace MapEditor::Services;

// "pasta;teste_ação_çéóê" and "mapa;coração_êxito" in explicit UTF-8 bytes.
constexpr std::string_view kPtDirUtf8 =
    "pasta;teste_a\xC3\xA7\xC3\xA3o_\xC3\xA7\xC3\xA9\xC3\xB3\xC3\xAA";
constexpr std::string_view kPtDirUpperUtf8 =
    "PASTA;TESTE_A\xC3\x87\xC3\x83O_\xC3\x87\xC3\x89\xC3\x93\xC3\x8A";
constexpr std::string_view kPtStemUtf8 =
    "mapa;cora\xC3\xA7\xC3\xA3o_\xC3\xAAxito";
constexpr std::string_view kPtMapFileUtf8 =
    "mapa;cora\xC3\xA7\xC3\xA3o_\xC3\xAAxito.otbm";

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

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
  void writeFile(const fs::path &p) const {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    require(f.is_open(), "Failed to open file for writing: " + Utils::fromUtf8Path(p));
    f.write(reinterpret_cast<const char *>(data.data()),
            static_cast<std::streamsize>(data.size()));
    require(f.good(), "Failed to write file: " + Utils::fromUtf8Path(p));
  }
};

void writeTextFile(const fs::path &p, std::string_view text) {
  fs::create_directories(p.parent_path());
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  require(f.is_open(), "Failed to open text file: " + Utils::fromUtf8Path(p));
  f.write(text.data(), static_cast<std::streamsize>(text.size()));
  require(f.good(), "Failed to write text file: " + Utils::fromUtf8Path(p));
}

void writeSyntheticGen6Dat(const fs::path &path, uint32_t sig, uint32_t sprite_id) {
  ByteWriter w;
  w.u32(sig);
  w.u16(100);
  w.u16(1);
  w.u16(0);
  w.u16(0);
  w.u8(0x10);
  w.u8(0xFE);
  w.u8(0xFF);
  for (int i = 0; i < 6; ++i) {
    w.u8(1);
  }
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
  w.u8(0xFF);
  w.u8(2);
  for (uint8_t gt = 0; gt < 2; ++gt) {
    w.u8(gt);
    for (int i = 0; i < 6; ++i) {
      w.u8(1);
    }
    w.u8(1);
    w.u32(sprite_id);
  }
  w.writeFile(path);
}

void writeSyntheticExtendedSpr(const fs::path &path, uint32_t sig) {
  ByteWriter w;
  w.u32(sig);
  w.u32(2u);
  w.u32(16u);
  w.u32(0u);
  w.u8(0xFF);
  w.u8(0x00);
  w.u8(0xFF);
  w.u16(8u);
  w.u16(2u);
  w.u16(1u);
  w.u8(10);
  w.u8(20);
  w.u8(30);
  w.u8(255);
  w.writeFile(path);
}

void testUtf8HelpersAndWin1252() {
  // stripSurroundingQuotes
  require(Utils::stripSurroundingQuotes("  \"C:\\pasta;a\xC3\xA7\xC3\xA3o\"  ") ==
              "C:\\pasta;a\xC3\xA7\xC3\xA3o",
          "stripSurroundingQuotes must remove outer Explorer quotes and spaces");
  require(Utils::stripSurroundingQuotes("\"unclosed") == "\"unclosed",
          "Unmatched leading quote must be preserved");
  require(Utils::stripSurroundingQuotes("O'Brien/mapa;1.otbm") ==
              "O'Brien/mapa;1.otbm",
          "Apostrophes must never be stripped");

  // isValidUtf8
  require(Utils::isValidUtf8("ASCII;123"), "ASCII must be valid UTF-8");
  require(Utils::isValidUtf8(kPtDirUtf8), "Portuguese UTF-8 must be valid");
  require(Utils::isValidUtf8("\xE2\x82\xAC\xF0\x9F\x98\x80"),
          "3-byte Euro and 4-byte emoji must be valid UTF-8");
  require(!Utils::isValidUtf8("\xC0\xAF"), "Overlong 2-byte sequence must fail");
  require(!Utils::isValidUtf8("\xE0\x80\xAF"), "Overlong 3-byte sequence must fail");
  require(!Utils::isValidUtf8("\xED\xA0\x80"), "UTF-16 surrogate must fail");
  require(!Utils::isValidUtf8("\xF4\x90\x80\x80"), "Codepoint > U+10FFFF must fail");
  require(!Utils::isValidUtf8("a\xE7\xE3o"), "Raw Windows-1252 bytes must fail UTF-8 check");
  require(!Utils::isValidUtf8("trunc\xC3"), "Truncated 2-byte sequence must fail");

  // win1252ToUtf8: verify 0x80..0x9F special table + 0xA0..0xFF Portuguese chars
  const std::string cp1252_sample =
      std::string("\x80\x85\x8A\x8C\x91\x92\x93\x94\x95\x96\x97\x99\x9F") +
      "a\xE7\xE3o_\xC7\xC3\xE9\xF3\xEA";
  const std::string utf8_sample = Utils::win1252ToUtf8(cp1252_sample);
  require(Utils::isValidUtf8(utf8_sample), "win1252ToUtf8 output must be valid UTF-8");
  const std::string expected =
      "\xE2\x82\xAC"         // 0x80 €
      "\xE2\x80\xA6"         // 0x85 …
      "\xC5\xA0"             // 0x8A Š
      "\xC5\x92"             // 0x8C Œ
      "\xE2\x80\x98"         // 0x91 ‘
      "\xE2\x80\x99"         // 0x92 ’
      "\xE2\x80\x9C"         // 0x93 “
      "\xE2\x80\x9D"         // 0x94 ”
      "\xE2\x80\xA2"         // 0x95 •
      "\xE2\x80\x93"         // 0x96 –
      "\xE2\x80\x94"         // 0x97 —
      "\xE2\x84\xA2"         // 0x99 ™
      "\xC5\xB8"             // 0x9F Ÿ
      "a\xC3\xA7\xC3\xA3o_\xC3\x87\xC3\x83\xC3\xA9\xC3\xB3\xC3\xAA";
  require(utf8_sample == expected, "win1252ToUtf8 mapping mismatch");
}

void testCopyTruncateAndImGuiHelpers() {
  // Multi-byte UTF-8 sequence with 1-, 2-, 3-, and 4-byte codepoints:
  // "a" + "ç"(2) + "ã"(2) + "€"(3) + "😀"(4) + "z" = 13 bytes
  const std::string src = "a\xC3\xA7\xC3\xA3\xE2\x82\xAC\xF0\x9F\x98\x80z";

  // Direct boundary tests for utf8PrevCharBoundary (including exact end, past-end, empty)
  require(Utils::utf8PrevCharBoundary("", 0u) == 0u,
          "utf8PrevCharBoundary empty string at 0 failed");
  require(Utils::utf8PrevCharBoundary("", 3u) == 0u,
          "utf8PrevCharBoundary empty string past-end failed");
  require(Utils::utf8PrevCharBoundary(src, 0u) == 0u,
          "utf8PrevCharBoundary at 0 failed");
  require(Utils::utf8PrevCharBoundary(src, 2u) == 1u,
          "utf8PrevCharBoundary mid-2-byte must back off to lead byte");
  require(Utils::utf8PrevCharBoundary(src, 7u) == 5u,
          "utf8PrevCharBoundary mid-3-byte must back off to lead byte");
  require(Utils::utf8PrevCharBoundary(src, 10u) == 8u,
          "utf8PrevCharBoundary mid-4-byte must back off to lead byte");
  require(Utils::utf8PrevCharBoundary(src, src.size()) == src.size(),
          "utf8PrevCharBoundary at exact size must return size without OOB read");
  require(Utils::utf8PrevCharBoundary(src, src.size() + 5u) == src.size(),
          "utf8PrevCharBoundary past end must clamp cleanly to size");

  // Direct tests for shared OS-illegal filename char predicates
  require(!Utils::hasOsIllegalFilenameChar(kPtMapFileUtf8),
          "hasOsIllegalFilenameChar must allow ';' and Portuguese UTF-8");
  require(Utils::isOsIllegalFilenameChar('\x01') &&
              Utils::isOsIllegalFilenameChar(':') &&
              Utils::hasOsIllegalFilenameChar("bad|name.otbm"),
          "isOsIllegalFilenameChar/hasOsIllegalFilenameChar must flag control and OS-illegal chars");

  auto checkSize = [&](auto tag) {
    constexpr size_t kN = decltype(tag)::value;
    std::array<char, kN> buf{};
    Utils::copyTruncate(buf, src);
    const std::string_view out(buf.data());
    require(Utils::isValidUtf8(out),
            "copyTruncate produced invalid UTF-8 at buffer size " + std::to_string(kN));
    require(src.starts_with(out), "copyTruncate output must be a prefix of source");
    require(out.size() < kN, "copyTruncate must null-terminate within buffer");
  };

  checkSize(std::integral_constant<size_t, 1>{});
  checkSize(std::integral_constant<size_t, 2>{});
  checkSize(std::integral_constant<size_t, 3>{}); // cuts inside 'ç' -> backs off to "a"
  checkSize(std::integral_constant<size_t, 4>{}); // "aç"
  checkSize(std::integral_constant<size_t, 5>{}); // cuts inside 'ã' -> backs off to "aç"
  checkSize(std::integral_constant<size_t, 6>{}); // "açã"
  checkSize(std::integral_constant<size_t, 7>{}); // cuts inside '€' -> backs off to "açã"
  checkSize(std::integral_constant<size_t, 8>{}); // cuts inside '€' -> backs off to "açã"
  checkSize(std::integral_constant<size_t, 9>{}); // "açã€"
  checkSize(std::integral_constant<size_t, 10>{}); // cuts inside emoji
  checkSize(std::integral_constant<size_t, 11>{}); // cuts inside emoji
  checkSize(std::integral_constant<size_t, 12>{}); // cuts inside emoji
  checkSize(std::integral_constant<size_t, 13>{}); // "açã€😀"
  checkSize(std::integral_constant<size_t, 14>{}); // full string

  std::array<char, 3> buf3{};
  Utils::copyTruncate(buf3, src);
  require(std::string_view(buf3.data()) == "a",
          "Buffer of 3 bytes must back off before 2-byte 'ç'");

  std::array<char, 10> buf10{};
  Utils::copyTruncate(buf10, src);
  require(std::string_view(buf10.data()) == "a\xC3\xA7\xC3\xA3\xE2\x82\xAC",
          "Buffer of 10 bytes must back off before 4-byte emoji");

  // UI::Utils::escapeImGuiLabel
  require(MapEditor::UI::Utils::escapeImGuiLabel("Map #1;a\xC3\xA7\xC3\xA3o.otbm") ==
              "Map #1;a\xC3\xA7\xC3\xA3o.otbm",
          "Single '#' must pass through unchanged");
  const std::string esc2 =
      MapEditor::UI::Utils::escapeImGuiLabel("mapa;a\xC3\xA7\xC3\xA3o##v2.otbm");
  require(esc2.find("##") == std::string::npos &&
              esc2.find("v2.otbm") != std::string::npos &&
              Utils::isValidUtf8(esc2),
          "escapeImGuiLabel must break '##' without losing text or UTF-8");
  const std::string esc4 = MapEditor::UI::Utils::escapeImGuiLabel("a####b");
  require(esc4.find("##") == std::string::npos && esc4 == "a# # # #b",
          "escapeImGuiLabel must neutralize arbitrary runs of '#'");

  // RecentMapsPanel::formatParentSubtitle UTF-8 boundary safety when parent ends with separator
  MapEditor::UI::RecentMapEntry recent;
  recent.path = Utils::toUtf8Path(
      "C:/usu\xC3\xA1rios/jo\xC3\xA3o/pasta;teste_a\xC3\xA7\xC3\xA3o_\xC3\xA7\xC3\xA9\xC3\xB3\xC3\xAA//");
  recent.filename = std::string(kPtMapFileUtf8);
  recent.last_modified = "2026-12-29 12:00";
  recent.exists = true;
  const std::string subtitle = MapEditor::UI::RecentMapsPanel::formatParentSubtitle(recent);
  require(Utils::isValidUtf8(subtitle),
          "RecentMapsPanel::formatParentSubtitle must never slice UTF-8 codepoints");
}

void testPathCaseCompareAndCreatureCycles(const fs::path &root) {
  const fs::path lower_dir = root / Utils::toUtf8Path(kPtDirUtf8);
  const fs::path upper_dir = root / Utils::toUtf8Path(kPtDirUpperUtf8);
  fs::create_directories(lower_dir);

#ifdef _WIN32
  require(Utils::equalsPathIgnoreCase(lower_dir, upper_dir),
          "equalsPathIgnoreCase must match Brazilian-Portuguese uppercase/lowercase on Windows");
  require(Utils::equalsPathIgnoreCase(lower_dir / "", upper_dir),
          "equalsPathIgnoreCase must normalize trailing separators on Windows");
#else
  require(!Utils::equalsPathIgnoreCase(lower_dir, upper_dir),
          "equalsPathIgnoreCase must distinguish mixed case on POSIX");
  require(Utils::equalsPathIgnoreCase(lower_dir / "", lower_dir),
          "equalsPathIgnoreCase must normalize trailing separators on POSIX");
#endif
  require(!Utils::equalsPathIgnoreCase(lower_dir, root / "other"),
          "equalsPathIgnoreCase must distinguish different paths");

  // ClientReadinessEvaluator relative & equivalence on mixed-case Portuguese paths
  const fs::path child = upper_dir / Utils::toUtf8Path("dados;a\xC3\xA7\xC3\xA3o.dat");
  const auto rel = ClientConfig::ClientReadinessEvaluator::tryRelativeToBaseDir(
      child, lower_dir);
#ifdef _WIN32
  require(rel.has_value() && *rel == "dados;a\xC3\xA7\xC3\xA3o.dat",
          "tryRelativeToBaseDir must fold Portuguese case on Windows");
  require(ClientConfig::ClientReadinessEvaluator::pathsEquivalent(lower_dir, upper_dir),
          "pathsEquivalent must fold Portuguese case on Windows");
#else
  require(!rel.has_value(),
          "tryRelativeToBaseDir must remain case-sensitive on POSIX");
  const auto exact_rel =
      ClientConfig::ClientReadinessEvaluator::tryRelativeToBaseDir(
          lower_dir / Utils::toUtf8Path("dados;a\xC3\xA7\xC3\xA3o.dat"),
          lower_dir);
  require(exact_rel.has_value() && *exact_rel == "dados;a\xC3\xA7\xC3\xA3o.dat",
          "tryRelativeToBaseDir must match exact UTF-8 case on POSIX");
  require(!ClientConfig::ClientReadinessEvaluator::pathsEquivalent(lower_dir, upper_dir),
          "pathsEquivalent must distinguish mixed case on POSIX");
  require(ClientConfig::ClientReadinessEvaluator::pathsEquivalent(lower_dir, lower_dir / ""),
          "pathsEquivalent must normalize trailing separators on POSIX");
#endif

  // OtCreatureXmlReader cycle dedup on accented paths
  const fs::path monster_file = lower_dir / Utils::toUtf8Path("drag\xC3\xA3o;fogo.xml");
  writeTextFile(monster_file,
                R"xml(<?xml version="1.0" encoding="UTF-8"?>
<monster name="Dragao Fogo">
  <look type="34"/>
</monster>)xml");
  const fs::path index_file = lower_dir / Utils::toUtf8Path("monstros;a\xC3\xA7\xC3\xA3o.xml");
  writeTextFile(index_file,
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                "<monsters>\n"
                "  <monster name=\"Dragao Fogo\" file=\"drag\xC3\xA3o;fogo.xml\"/>\n"
                "  <monster name=\"Dragao Fogo\" file=\"DRAG\xC3\x83O;FOGO.XML\"/>\n"
                "</monsters>\n");
  const auto read_res = OtCreatureXmlReader::read(index_file);
  require(read_res.success, "OtCreatureXmlReader failed on UTF-8+';' path: " + read_res.error);
#ifdef _WIN32
  require(read_res.creatures.size() == 1u && !read_res.warnings.empty(),
          "OtCreatureXmlReader must deduplicate accented mixed-case includes on Windows");
#else
  require(read_res.creatures.size() == 1u && !read_res.warnings.empty(),
          "OtCreatureXmlReader should parse the existing accented monster XML and warn on missing mixed-case duplicate on POSIX");
#endif
}

void testClientPersistenceDetectionAndDataService(const fs::path &root) {
  const fs::path client_dir = root / Utils::toUtf8Path(kPtDirUtf8);
  fs::create_directories(client_dir);

  const std::string dat_name = "dados;a\xC3\xA7\xC3\xA3o.dat";
  const std::string spr_name = "sprites;cora\xC3\xA7\xC3\xA3o.spr";
  const fs::path dat_path = client_dir / Utils::toUtf8Path(dat_name);
  const fs::path spr_path = client_dir / Utils::toUtf8Path(spr_name);
  const fs::path custom_otb = client_dir / Utils::toUtf8Path("itens;a\xC3\xA7\xC3\xA3o.otb");
  const fs::path custom_xml = client_dir / Utils::toUtf8Path("itens;a\xC3\xA7\xC3\xA3o.xml");

  constexpr uint32_t kDatSig = 0x55AA1234u;
  constexpr uint32_t kSprSig = 0x66BB5678u;
  writeSyntheticGen6Dat(dat_path, kDatSig, 1u);
  writeSyntheticExtendedSpr(spr_path, kSprSig);
  writeTextFile(custom_otb, "otb_placeholder");
  writeTextFile(custom_xml, "<?xml version=\"1.0\"?><items/>");

  // 1. ClientVersionPersistence TOML save + reload + export/import round-trip
  ClientVersion cv(1098u, 1098u, std::string("Cliente ") + std::string(kPtStemUtf8), 57u);
  cv.setDataSource(ItemDataSource::DAT);
  cv.setDatFormat(DatFormat::Format1057);
  cv.setClientPath(client_dir);
  cv.setMetadataFile(dat_name);
  cv.setSpritesFile(spr_name);
  cv.setCustomItemsDbPath(custom_otb);
  cv.setCustomItemsXmlPath(custom_xml);
  cv.setDatSignature(kDatSig);
  cv.setSprSignature(kSprSig);
  cv.setExtended(true);
  cv.setFrameDurations(true);
  cv.setFrameGroups(true);
  cv.setDefault(true);

  std::map<uint32_t, ClientVersion> saved_map;
  saved_map.emplace(cv.getIndex(), cv);
  const fs::path toml_path = client_dir / Utils::toUtf8Path("clientes;salvos_a\xC3\xA7\xC3\xA3o.toml");
  std::string save_err;
  require(ClientVersionPersistence::saveToToml(toml_path, saved_map, cv.getIndex(), &save_err),
          "saveToToml failed: " + save_err);

  const auto [loaded_map, default_idx] = ClientVersionPersistence::loadFromToml(toml_path);
  require(default_idx == cv.getIndex() && loaded_map.size() == 1u,
          "loadFromToml failed to restore client profile");
  const ClientVersion &reloaded = loaded_map.at(cv.getIndex());
  require(reloaded.getClientPath() == client_dir && fs::exists(reloaded.getClientPath()),
          "Reloaded clientPath corrupted on UTF-8+';' path");
  require(reloaded.getCustomItemsDbPath() == custom_otb &&
              fs::exists(reloaded.getCustomItemsDbPath()),
          "Reloaded customItemsDbPath corrupted on UTF-8+';' path");
  require(reloaded.getCustomItemsXmlPath() == custom_xml &&
              fs::exists(reloaded.getCustomItemsXmlPath()),
          "Reloaded customItemsXmlPath corrupted on UTF-8+';' path");

  const fs::path exported_toml = client_dir / Utils::toUtf8Path("perfil;export_a\xC3\xA7\xC3\xA3o.toml");
  require(ClientVersionPersistence::exportProfileToToml(exported_toml, cv, false, &save_err),
          "exportProfileToToml failed: " + save_err);
  const auto imported = ClientVersionPersistence::importProfileFromToml(exported_toml, &save_err);
  require(imported.has_value() && imported->getClientPath() == client_dir,
          "importProfileFromToml corrupted UTF-8+';' clientPath");

  // 2. ClientAssetDetector on UTF-8+';' directory
  const auto detected = ClientAssetDetector::detectDetailed(
      client_dir, dat_name, spr_name, {}, {});
  require(detected.fatal_error.empty(),
          "ClientAssetDetector failed on UTF-8+';' dir: " + detected.fatal_error);
  require(detected.base.dat_signature.has_value() && *detected.base.dat_signature == kDatSig,
          "ClientAssetDetector failed to read DAT signature in UTF-8+';' dir");
  require(detected.base.spr_signature.has_value() && *detected.base.spr_signature == kSprSig,
          "ClientAssetDetector failed to read SPR signature in UTF-8+';' dir");

  // 3. ClientDataService::load with custom UTF-8+';' metadata/sprites filenames
  ClientDataService cds;
  const auto load_res = cds.load(client_dir, {}, reloaded, ItemDataSource::DAT, nullptr, false);
  require(load_res.success && load_res.item_count >= 1u && load_res.dat_signature == kDatSig,
          "ClientDataService::load failed on UTF-8+';' client/custom filenames: " + load_res.error);

  // 4. ClientFormMapper quote stripping on pasted UTF-8+';' path
  MapEditor::TestSupport::TempPlatformPaths tp(root, root / "cfg");
  StoragePaths storage_paths(&tp);
  ClientConfig::ClientFormMapper mapper(storage_paths);
  ClientConfig::ClientConfigDraft draft;
  draft.client = cv;
  const std::string quoted_path = "\"" + Utils::fromUtf8Path(client_dir) + "\"";
  (void)mapper.applyTextField(draft, ClientConfig::ClientConfigTextField::ClientPath,
                              quoted_path, true, false, cv.getIndex());
  require(Utils::equalsPathIgnoreCase(draft.client.getClientPath(), client_dir),
          "ClientFormMapper must strip Explorer quotes from pasted UTF-8+';' path");
}

void testMapSaveReloadSidecarsAndMinimapExport(const fs::path &root) {
  const fs::path map_dir = root / Utils::toUtf8Path(kPtDirUtf8);
  fs::create_directories(map_dir);
  const fs::path otbm_path = map_dir / Utils::toUtf8Path(kPtMapFileUtf8);

  ChunkedMap map;
  map.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);
  map.setName(std::string(kPtStemUtf8));
  map.setFormatProfile(resolveDefaultProfileForFamily(ServerFamily::Tfs));

  // Populate ground tile, house, spawn + creature, waypoint
  ItemType grass_type;
  grass_type.server_id = 100u;
  grass_type.client_id = 100u;
  grass_type.minimap_color = 24u;
  grass_type.speed = 100u;
  const Position pos{10, 10, 7};
  Tile *tile = map.getOrCreateTile(pos);
  require(tile != nullptr, "Failed to create tile");
  tile->emplaceGround(100u, &grass_type);
  tile->setHouseId(1u);

  auto house = std::make_unique<House>(1u);
  house->name = "Casa Coracao";
  house->entry_position = pos;
  house->town_id = 1u;
  house->addTile(pos);
  map.addHouse(std::move(house));

  tile->setSpawn(std::make_unique<Spawn>(pos, 2));

  auto creature = std::make_unique<Creature>("Rat", 60);
  creature->setPosition(pos);
  tile->setCreature(std::move(creature));

  map.addWaypoint("Templo;Acao", pos);

  // Save map + sidecars to UTF-8+';' path
  MapSavingService saver;
  const MapSaveResult save_res = saver.save(otbm_path, map);
  require(save_res.success, "MapSavingService::save failed on UTF-8+';' path: " + save_res.error);
  require(fs::exists(otbm_path), "Saved OTBM missing on disk");
  const fs::path expected_house = map_dir / Utils::toUtf8Path(std::string(kPtStemUtf8) + "-house.xml");
  const fs::path expected_spawn = map_dir / Utils::toUtf8Path(std::string(kPtStemUtf8) + "-spawn.xml");
  require(fs::exists(expected_house), "Saved UTF-8+';' house sidecar missing on disk");
  require(fs::exists(expected_spawn), "Saved UTF-8+';' spawn sidecar missing on disk");

  // Reload OTBM + sidecars
  const OtbmReadResult read_res = OtbmReader::read(otbm_path);
  require(read_res.success && read_res.map != nullptr,
          "OtbmReader::read failed on UTF-8+';' path: " + read_res.error);
  read_res.map->setFormatProfile(resolveDefaultProfileForFamily(ServerFamily::Tfs));

  const auto zone_codecs = ZoneCodecRegistry::createDefault();
  std::vector<std::string> warnings;
  (void)MapSidecarLoader::loadAll(
      otbm_path, *read_res.map,
      SidecarLoadOptions{.zone_codecs = &zone_codecs}, warnings);

  require(read_res.map->getHouse(1u) != nullptr, "House sidecar not reloaded from UTF-8+';' path");
  const Tile *reloaded_tile = read_res.map->getTile(pos);
  require(reloaded_tile && reloaded_tile->hasGround() && reloaded_tile->hasSpawn() &&
              reloaded_tile->hasCreature() && reloaded_tile->getCreature()->name == "Rat",
          "Spawn/creature sidecar not reloaded from UTF-8+';' path");
  require(!read_res.map->getWaypoints().empty(), "Waypoints lost on UTF-8+';' round-trip");

  // Legacy RME Windows-1252 sidecar fallback: raw CP-1252 header bytes resolve UTF-8 file on disk
  const std::string legacy_cp1252_house = "mapa;cora\xE7\xE3o_\xEAxito-house.xml";
  const std::string legacy_cp1252_spawn = "mapa;cora\xE7\xE3o_\xEAxito-spawn.xml";
  const auto resolved_legacy = resolveSidecarFilePath(map_dir, legacy_cp1252_house);
  require(resolved_legacy.exists && resolved_legacy.path == expected_house,
          "resolveSidecarFilePath failed Windows-1252 -> UTF-8 sidecar fallback");

  SpawnProbeInput spawn_probe;
  spawn_probe.otbm_path = otbm_path;
  spawn_probe.otbm_version = toRawOtbmVersion(OtbmVersion::V3);
  spawn_probe.header_spawn_file = legacy_cp1252_spawn;
  require(MapFormatDetector::detectSpawnMode(spawn_probe) == SpawnStorageMode::Unified,
          "MapFormatDetector failed to inspect legacy CP-1252 spawn sidecar XML");

  // CanaryZoneCodec legacy CP-1252 sidecar fallback
  const fs::path zone_file_disk = map_dir / Utils::toUtf8Path(std::string(kPtStemUtf8) + "-zones.xml");
  writeTextFile(zone_file_disk,
                R"xml(<?xml version="1.0" encoding="UTF-8"?><zones><zone name="Acao" zoneid="1"/></zones>)xml");
  const std::string legacy_cp1252_zone = "mapa;cora\xE7\xE3o_\xEAxito-zones.xml";
  CanaryZoneCodec canary_codec;
  ZoneProbeContext zone_ctx;
  zone_ctx.otbm_path = otbm_path;
  zone_ctx.stem = std::string(kPtStemUtf8);
  zone_ctx.header_zone_file = legacy_cp1252_zone;
  std::string probed_rel;
  require(canary_codec.probe(zone_ctx, &probed_rel) == ProbeConfidence::DeclaredInHeader &&
              Utils::isValidUtf8(probed_rel),
          "CanaryZoneCodec::probe failed legacy CP-1252 -> UTF-8 conversion");

  // CanaryZoneCodec::readSidecar with raw CP-1252 header bytes resolves UTF-8 file on disk
  // and normalizes ChunkedMap::zone_file to valid UTF-8 (P0-15).
  {
    ChunkedMap canary_map;
    canary_map.createNew(32, 32, 1330, toRawOtbmVersion(OtbmVersion::V5), 0, 0);
    canary_map.setZoneStore(std::make_unique<CanaryZoneStore>());
    canary_map.setZoneFile(legacy_cp1252_zone);
    std::vector<std::string> zone_warnings;
    require(canary_codec.readSidecar(map_dir, "unrelated_stem", canary_map,
                                     *canary_map.getZoneStore(), zone_warnings),
            "CanaryZoneCodec::readSidecar failed legacy CP-1252 -> UTF-8 fallback");
    require(canary_map.getZoneName(1u) == "Acao",
            "CanaryZoneCodec::readSidecar did not load zone definition from UTF-8 file");
    require(Utils::isValidUtf8(canary_map.getZoneFile()) &&
                canary_map.getZoneFile() == std::string(kPtStemUtf8) + "-zones.xml",
            "P0-15: CanaryZoneCodec::readSidecar must normalize CP-1252 zone_file to UTF-8");
  }

  // P0-15: Legacy Win-1252 sidecar load -> normalize -> edit -> save -> reload round-trip
  // must preserve edits with zero U+FFFD replacement-character files.
  {
    const fs::path legacy_dir = root / Utils::toUtf8Path("legacy_cp1252_rt");
    fs::create_directories(legacy_dir);
    const fs::path legacy_otbm = legacy_dir / Utils::toUtf8Path(kPtMapFileUtf8);
    const std::string expected_utf8_house = std::string(kPtStemUtf8) + "-house.xml";
    const std::string expected_utf8_spawn = std::string(kPtStemUtf8) + "-spawn.xml";

    fs::copy_file(expected_house,
                  legacy_dir / Utils::toUtf8Path(expected_utf8_house),
                  fs::copy_options::overwrite_existing);
    fs::copy_file(expected_spawn,
                  legacy_dir / Utils::toUtf8Path(expected_utf8_spawn),
                  fs::copy_options::overwrite_existing);

    ChunkedMap legacy_map;
    legacy_map.createNew(32, 32, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);
    legacy_map.setFormatProfile(resolveDefaultProfileForFamily(ServerFamily::Tfs));
    legacy_map.getOrCreateTile(pos)->emplaceGround(100u, &grass_type);
    legacy_map.getTile(pos)->setHouseId(1u);
    legacy_map.setHouseFile(legacy_cp1252_house);
    legacy_map.setSpawnFile(legacy_cp1252_spawn);
    std::vector<std::string> legacy_warnings;
    (void)MapSidecarLoader::loadAll(
        legacy_otbm, legacy_map,
        SidecarLoadOptions{.zone_codecs = &zone_codecs}, legacy_warnings);
    require(legacy_map.getHouse(1u) != nullptr && legacy_map.getTile(pos) != nullptr &&
                legacy_map.getTile(pos)->hasCreature(),
            "MapSidecarLoader failed to load legacy CP-1252 referenced sidecars");
    require(Utils::isValidUtf8(legacy_map.getHouseFile()) &&
                legacy_map.getHouseFile() == expected_utf8_house &&
                Utils::isValidUtf8(legacy_map.getSpawnFile()) &&
                legacy_map.getSpawnFile() == expected_utf8_spawn,
            "P0-15: MapSidecarLoader must normalize legacy CP-1252 sidecar names to UTF-8");

    // Edit loaded house and spawn, then save and reload to verify zero silent data loss
    legacy_map.getMutableHouse(1u)->name = "Casa Editada";
    const Position pos2{11, 10, 7};
    Tile *t2 = legacy_map.getOrCreateTile(pos2);
    t2->emplaceGround(100u, &grass_type);
    auto rat2 = std::make_unique<Creature>("Cave Rat", 60);
    rat2->setPosition(pos2);
    t2->setCreature(std::move(rat2));

    const MapSaveResult rt_save = saver.save(legacy_otbm, legacy_map);
    require(rt_save.success,
            "P0-15: Re-saving legacy normalized map failed: " + rt_save.error);

    for (const auto &entry : fs::directory_iterator(legacy_dir)) {
      const std::string fname = Utils::fromUtf8Path(entry.path().filename());
      require(fname.find("\xEF\xBF\xBD") == std::string::npos,
              "P0-15: Re-saving legacy CP-1252 map produced U+FFFD file: " + fname);
    }

    const OtbmReadResult rt_read = OtbmReader::read(legacy_otbm);
    require(rt_read.success && rt_read.map != nullptr,
            "P0-15: Reloading re-saved legacy map failed: " + rt_read.error);
    rt_read.map->setFormatProfile(resolveDefaultProfileForFamily(ServerFamily::Tfs));
    std::vector<std::string> rt_warnings;
    (void)MapSidecarLoader::loadAll(
        legacy_otbm, *rt_read.map,
        SidecarLoadOptions{.zone_codecs = &zone_codecs}, rt_warnings);
    require(rt_read.map->getHouse(1u) != nullptr &&
                rt_read.map->getHouse(1u)->name == "Casa Editada",
            "P0-15: Edited house name lost after legacy CP-1252 save/reload");
    require(rt_read.map->getTile(pos2) != nullptr &&
                rt_read.map->getTile(pos2)->hasCreature() &&
                rt_read.map->getTile(pos2)->getCreature()->name == "Cave Rat",
            "P0-15: Added creature lost after legacy CP-1252 save/reload");

    // Defense-in-depth: MapSavingService::save directly on raw CP-1252 strings
    // without prior MapSidecarLoader normalization still decodes to UTF-8.
    legacy_map.setHouseFile(legacy_cp1252_house);
    legacy_map.setSpawnFile(legacy_cp1252_spawn);
    const MapSaveResult direct_save = saver.save(legacy_otbm, legacy_map);
    require(direct_save.success &&
                Utils::isValidUtf8(legacy_map.getHouseFile()) &&
                Utils::isValidUtf8(legacy_map.getSpawnFile()) &&
                legacy_map.getHouseFile() == expected_utf8_house &&
                legacy_map.getSpawnFile() == expected_utf8_spawn,
            "P0-15: MapSavingService defense-in-depth CP-1252 decode failed");

    // P2-14: Save As with new stem clears stale waypoint_file when !write_waypoints.
    legacy_map.setWaypointFile("stale-waypoint.xml");
    const fs::path save_as_otbm = legacy_dir / "renamed_copy.otbm";
    const MapSaveResult save_as_res = saver.save(
        save_as_otbm, legacy_map,
        MapSaveOptions{.derive_fresh_sidecar_names = true, .is_save_as = true});
    require(save_as_res.success && legacy_map.getWaypointFile().empty(),
            "P2-14: Save As must clear stale waypoint_file when XML waypoints are not written");
  }

  // MinimapExportService PNG + OTMM write into UTF-8+';' directory
  MinimapExportOptions png_opts;
  png_opts.format = MinimapExportFormat::Png;
  png_opts.output_dir = map_dir;
  png_opts.base_name = std::string(kPtStemUtf8);
  png_opts.floors[7] = true;
  png_opts.chunk_size = 512;
  const auto png_res = MinimapExportService::exportMap(map, nullptr, png_opts);
  require(png_res.success && png_res.files_written > 0 && !png_res.written_paths.empty(),
          "MinimapExportService PNG failed on UTF-8+';' dir: " + png_res.error);
  for (const auto &written : png_res.written_paths) {
    require(fs::is_regular_file(written) && fs::file_size(written) > 0u,
            "Exported minimap PNG missing or empty: " + Utils::fromUtf8Path(written));
  }

  MinimapExportOptions otmm_opts = png_opts;
  otmm_opts.format = MinimapExportFormat::Otmm;
  const auto otmm_res = MinimapExportService::exportMap(map, nullptr, otmm_opts);
  require(otmm_res.success && otmm_res.files_written == 1 && !otmm_res.written_paths.empty(),
          "MinimapExportService OTMM failed on UTF-8+';' dir: " + otmm_res.error);
  require(fs::is_regular_file(otmm_res.written_paths.front()) &&
              fs::file_size(otmm_res.written_paths.front()) > 0u,
          "Exported OTMM missing or empty");
}

} // namespace

TME_TEST_MAIN(PathUtf8AndSpecialCharsTests) {
  try {
    TestHarness::ScopedTempDir tmp("tme_path_utf8_special");
    testUtf8HelpersAndWin1252();
    testCopyTruncateAndImGuiHelpers();
    testPathCaseCompareAndCreatureCycles(tmp.path);
    testClientPersistenceDetectionAndDataService(tmp.path);
    testMapSaveReloadSidecarsAndMinimapExport(tmp.path);
    std::cout << "PathUtf8AndSpecialCharsTests: all checks passed.\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "PathUtf8AndSpecialCharsTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
