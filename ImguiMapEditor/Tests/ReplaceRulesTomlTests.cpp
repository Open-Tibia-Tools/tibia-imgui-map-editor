#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "IO/ReplaceRulesTomlCodec.h"
#include "Services/Replace/ReplaceRuleIdResolver.h"
#include "Services/Replace/ReplaceRulesStore.h"
#include "Utils/PathUtf8.h"
#include "Tests/TestEntry.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace {

using MapEditor::Domain::ItemDefinitionStore;
using MapEditor::Domain::ItemType;
using MapEditor::Domain::Replace::kChanceMax;
using MapEditor::Domain::Replace::kChanceScale;
using MapEditor::Domain::Replace::kMaxRuleSetNameLength;
using MapEditor::Domain::Replace::kReplaceRulesSchemaVersion;
using MapEditor::Domain::Replace::kTrashItemId;
using MapEditor::Domain::Replace::PersistedItemRef;
using MapEditor::Domain::Replace::PersistedRuleGroup;
using MapEditor::Domain::Replace::PersistedRuleSet;
using MapEditor::Domain::Replace::PersistedTarget;
using MapEditor::Domain::Replace::ReplacementTarget;
using MapEditor::Domain::Replace::ReplaceRulesDocument;
using MapEditor::Domain::Replace::RuleAction;
using MapEditor::Domain::Replace::RuleGroup;
using MapEditor::IO::ReplaceRulesTomlCodec;
using MapEditor::Services::Replace::ReplaceRuleIdResolver;
using MapEditor::Services::Replace::ReplaceRulesStore;
using MapEditor::Utils::toUtf8Path;

void require(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

std::string readFileText(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  require(in.is_open(), "failed to open file for text inspection");
  std::ostringstream oss;
  oss << in.rdbuf();
  return oss.str();
}

ItemType makeDef(uint16_t sid, uint32_t cid) {
  ItemType t;
  t.server_id = sid;
  t.client_id = cid;
  return t;
}

struct TempDirGuard {
  std::filesystem::path dir;

  explicit TempDirGuard(std::string_view tag) {
    const auto stamp =
        std::chrono::steady_clock::now().time_since_epoch().count();
    std::error_code ec;
    dir = std::filesystem::temp_directory_path(ec) /
          toUtf8Path("tme_replace_toml_tests_" + std::string(tag) + "_" +
                     std::to_string(stamp));
    std::filesystem::create_directories(dir, ec);
    require(!ec, "failed to create temp directory");
  }

  ~TempDirGuard() {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  }
};

void testV2RoundTripOmissionUnicodePathAndAtomicCleanliness() {
  TempDirGuard tmp("roundtrip_v2");
  // UTF-8 path with Polish diacritics & Japanese characters.
  const std::filesystem::path unicode_dir =
      tmp.dir / toUtf8Path("z\xC3\xB3\xC5\x82\xC4\x87_\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E");
  const std::filesystem::path toml_path = unicode_dir / "replace_rules.toml";

  ReplaceRulesDocument doc;
  doc.schema_version = kReplaceRulesSchemaVersion;
  doc.chance_scale = kChanceScale;

  PersistedRuleSet zeta;
  zeta.name = "Zeta Empty";

  PersistedRuleSet forest;
  forest.name = "Forest Cleanup";
  forest.rules = {
      PersistedRuleGroup{
          .sources = {{.client_id = 1783, .server_id = 1296},
                      {.client_id = 1784, .server_id = 0}},
          .action = RuleAction::Replace,
          .remove = false,
          .targets = {{{.client_id = 11498, .server_id = 12454}, 60},
                      {{.client_id = 11499, .server_id = 0}, 40}},
      },
      PersistedRuleGroup{
          .sources = {{.client_id = 0, .server_id = 305}},
          .action = RuleAction::Add,
          .remove = false,
          .targets = {{{.client_id = 0, .server_id = 401}, 100}},
      },
      PersistedRuleGroup{
          .sources = {{.client_id = 4526, .server_id = 4526}},
          .action = RuleAction::Replace,
          .remove = true,
          .targets = {},
      },
  };

  // Deliberately insert unsorted to verify deterministic sorting on save/load.
  doc.rule_sets = {zeta, forest};

  const auto save_res = ReplaceRulesTomlCodec::saveToFile(toml_path, doc);
  require(save_res.ok, "atomic saveToFile failed");

  // Verify no leftover temp files remain alongside replace_rules.toml.
  size_t file_count = 0;
  std::error_code ec;
  for (const auto &entry : std::filesystem::directory_iterator(unicode_dir, ec)) {
    require(!ec, "directory iteration error");
    (void)entry;
    ++file_count;
  }
  require(file_count == 1u, "expected exactly 1 file (no leftover temp files)");

  // Verify clean omission of zero fields in emitted TOML text.
  const std::string text = readFileText(toml_path);
  require(text.find("schema_version = 2") != std::string::npos,
          "expected schema_version = 2 in emitted TOML");
  require(text.find("{ client_id = 1783, server_id = 1296 }") != std::string::npos,
          "expected client_id + server_id inline table");
  require(text.find("{ client_id = 1784 }") != std::string::npos,
          "expected server_id omitted when 0");
  require(text.find("{ server_id = 305 }") != std::string::npos,
          "expected client_id omitted when 0");
  require(text.find("{ client_id = 11499, probability = 40 }") != std::string::npos,
          "expected target server_id omitted when 0");
  require(text.find("{ server_id = 401, probability = 100 }") != std::string::npos,
          "expected target client_id omitted when 0");

  const auto load_res = ReplaceRulesTomlCodec::loadFromFile(toml_path);
  require(load_res.ok && load_res.file_existed, "loadFromFile failed");
  require(load_res.document.schema_version == kReplaceRulesSchemaVersion,
          "schema_version mismatch");
  require(load_res.document.chance_scale == kChanceScale,
          "chance_scale mismatch");
  require(load_res.document.rule_sets.size() == 2u, "expected 2 rule sets");
  require(load_res.document.rule_sets[0].name == "Forest Cleanup",
          "rule sets must be sorted alphabetically");
  require(load_res.document.rule_sets[1].name == "Zeta Empty",
          "second rule set mismatch");
  require(load_res.document.rule_sets[0] == forest,
          "Forest Cleanup v2 round-trip mismatch");
  require(load_res.document.rule_sets[1] == zeta,
          "Zeta Empty v2 round-trip mismatch");
}

void testLegacyV1BackwardCompatibilityAndMigrations() {
  TempDirGuard tmp("legacy_v1");
  const std::filesystem::path toml_path = tmp.dir / "legacy_rules.toml";

  {
    std::ofstream out(toml_path, std::ios::binary);
    require(out.is_open(), "failed to write legacy test TOML");
    out << "schema_version = 1\n"
        << "chance_scale = 10\n\n"
        << "[[rule_sets]]\n"
        << "name = \"Legacy Pack\"\n\n"
        << "[[rule_sets.rules]]\n"
        << "from_id = 100\n"
        << "action = \"replace\"\n"
        << "remove = false\n"
        << "targets = [\n"
        << "  { id = 200, probability = 600 },\n"
        << "  { id = 201, probability = 400, action = \"add\" }\n"
        << "]\n\n"
        << "[[rule_sets.rules]]\n"
        << "sources = [1296, 1297]\n"
        << "action = \"replace\"\n"
        << "remove = false\n"
        << "targets = [\n"
        << "  { id = 12454, probability = 1000 }\n"
        << "]\n\n"
        << "[[rule_sets.rules]]\n"
        << "sources = [300]\n"
        << "action = \"replace\"\n"
        << "remove = false\n"
        << "targets = [\n"
        << "  { id = " << kTrashItemId << ", probability = 1000 }\n"
        << "]\n\n"
        << "[[rule_sets]]\n"
        << "name = \"Invalid/Name\"\n"
        << "rules = []\n";
  }

  const auto loaded = ReplaceRulesTomlCodec::loadFromFile(toml_path);
  require(loaded.ok && loaded.file_existed, "legacy load failed");
  require(loaded.document.schema_version == 1u,
          "loaded legacy schema_version should be 1");
  require(loaded.document.chance_scale == kChanceScale,
          "chance_scale must normalize to kChanceScale");
  require(loaded.document.rule_sets.size() == 1u,
          "invalid rule set name should be skipped");

  const auto &rs = loaded.document.rule_sets[0];
  require(rs.name == "Legacy Pack", "legacy pack name mismatch");
  require(rs.rules.size() == 3u, "expected 3 rules in legacy pack");

  require(rs.rules[0].sources == std::vector<PersistedItemRef>{{0u, 100u}},
          "legacy from_id failed to parse into PersistedItemRef");
  require(rs.rules[0].action == RuleAction::Add,
          "legacy per-target add action failed to migrate");
  require(rs.rules[0].targets.size() == 2u &&
              rs.rules[0].targets[0] == PersistedTarget{{0u, 200u}, 60} &&
              rs.rules[0].targets[1] == PersistedTarget{{0u, 201u}, 40},
          "legacy target id + chance_scale normalization failed");

  require(rs.rules[1].sources ==
              std::vector<PersistedItemRef>{{0u, 1296u}, {0u, 1297u}},
          "legacy integer array sources = [1296, 1297] parse failed");
  require(rs.rules[1].targets ==
              std::vector<PersistedTarget>{{{0u, 12454u}, 100}},
          "legacy v1 target parse failed");

  require(rs.rules[2].remove && rs.rules[2].targets.empty(),
          "kTrashItemId target must convert to remove=true with empty targets");
}

void testIdResolverCrossClientAndDisambiguation() {
  ItemDefinitionStore otb_store;
  otb_store.setItems({
      makeDef(1296, 1783), // Primary OTB SID for CID 1783
      makeDef(1297, 1783), // Secondary OTB SID sharing CID 1783!
      makeDef(12454, 11498),
      makeDef(12455, 11499),
  });

  ItemDefinitionStore proto_store;
  proto_store.setItems({
      makeDef(1783, 1783),
      makeDef(11498, 11498),
      makeDef(11499, 11499),
      // Note: SID 1296 in proto is a totally unrelated item CID 1296!
      makeDef(1296, 1296),
  });

  // 1. OTB save -> Protobuf load (SID 1296/CID 1783 -> active 1783)
  const std::vector<RuleGroup> otb_live = {
      RuleGroup{.sources = {1296u}, .targets = {{12454u, 100}}},
  };
  const auto encoded_from_otb =
      ReplaceRuleIdResolver::encodeForPersistence(otb_live, &otb_store, true);
  require(encoded_from_otb.size() == 1u &&
              encoded_from_otb[0].sources ==
                  std::vector<PersistedItemRef>{{1783u, 1296u}} &&
              encoded_from_otb[0].targets ==
                  std::vector<PersistedTarget>{{{11498u, 12454u}, 100}},
          "OTB encode must record both client_id and server_id");

  const auto loaded_in_proto = ReplaceRuleIdResolver::resolveForActiveClient(
      encoded_from_otb, &proto_store, false);
  require(loaded_in_proto.unresolved_items == 0u &&
              loaded_in_proto.resolved_via_client_id == 2u &&
              loaded_in_proto.rules.size() == 1u &&
              loaded_in_proto.rules[0].sources == std::vector<uint16_t>{1783u} &&
              loaded_in_proto.rules[0].targets ==
                  std::vector<ReplacementTarget>{{11498u, 100}},
          "OTB -> no-OTB resolution must remap via client_id");

  // 2. Protobuf save (omits server_id) -> OTB load (CID 1783 -> SID 1296)
  const auto encoded_from_proto = ReplaceRuleIdResolver::encodeForPersistence(
      loaded_in_proto.rules, &proto_store, false);
  require(encoded_from_proto.size() == 1u &&
              encoded_from_proto[0].sources ==
                  std::vector<PersistedItemRef>{{1783u, 0u}} &&
              encoded_from_proto[0].targets ==
                  std::vector<PersistedTarget>{{{11498u, 0u}, 100}},
          "no-OTB encode must set server_id = 0");

  const auto loaded_in_otb = ReplaceRuleIdResolver::resolveForActiveClient(
      encoded_from_proto, &otb_store, true);
  require(loaded_in_otb.unresolved_items == 0u &&
              loaded_in_otb.resolved_via_client_id == 2u &&
              loaded_in_otb.rules.size() == 1u &&
              loaded_in_otb.rules[0].sources == std::vector<uint16_t>{1296u} &&
              loaded_in_otb.rules[0].targets ==
                  std::vector<ReplacementTarget>{{12454u, 100}},
          "no-OTB -> OTB resolution must map client_id to active OTB server_id");

  // 3. Multi-SID sharing 1 client_id under OTB preserves exact server_id (1297)
  const std::vector<RuleGroup> disambig_live = {
      RuleGroup{.sources = {1297u}, .targets = {{12454u, 100}}},
  };
  const auto encoded_disambig = ReplaceRuleIdResolver::encodeForPersistence(
      disambig_live, &otb_store, true);
  require(encoded_disambig[0].sources[0] == PersistedItemRef{1783u, 1297u},
          "multi-SID OTB encode failed");
  const auto resolved_disambig = ReplaceRuleIdResolver::resolveForActiveClient(
      encoded_disambig, &otb_store, true);
  require(resolved_disambig.unresolved_items == 0u &&
              resolved_disambig.resolved_via_client_id == 0u &&
              resolved_disambig.rules[0].sources == std::vector<uint16_t>{1297u},
          "multi-SID OTB disambiguation must preserve exact server_id 1297");

  // 4. Duplicate sources collapsed & partial unresolved target skipped cleanly
  const std::vector<PersistedRuleGroup> mixed = {
      PersistedRuleGroup{
          .sources = {{1783u, 1296u}, {1783u, 1297u}},
          .targets = {{{11498u, 12454u}, 60}, {{99999u, 0u}, 40}},
      },
      PersistedRuleGroup{
          .sources = {{88888u, 0u}},
          .targets = {{{77777u, 0u}, 100}},
      },
  };
  const auto resolved_mixed = ReplaceRuleIdResolver::resolveForActiveClient(
      mixed, &proto_store, false);
  require(resolved_mixed.unresolved_items == 3u &&
              resolved_mixed.rules.size() == 1u &&
              resolved_mixed.rules[0].sources == std::vector<uint16_t>{1783u} &&
              resolved_mixed.rules[0].targets ==
                  std::vector<ReplacementTarget>{{11498u, 60}},
          "source deduplication, unresolved skip, and probability preservation failed");
}

void testMissingAndCorruptFileResilience() {
  TempDirGuard tmp("resilience");
  const std::filesystem::path missing_path = tmp.dir / "does_not_exist.toml";
  const auto missing = ReplaceRulesTomlCodec::loadFromFile(missing_path);
  require(missing.ok && !missing.file_existed,
          "missing file must return ok=true, file_existed=false");
  require(missing.document.rule_sets.empty(),
          "missing file document must be empty");

  const std::filesystem::path corrupt_path = tmp.dir / "corrupt.toml";
  {
    std::ofstream out(corrupt_path, std::ios::binary);
    out << "[[rule_sets]\nname = \"unterminated\n";
  }
  const auto corrupt = ReplaceRulesTomlCodec::loadFromFile(corrupt_path);
  require(!corrupt.ok && corrupt.file_existed && !corrupt.error.empty(),
          "corrupt TOML must return ok=false with descriptive error");
}

void testStoreValidationCrudAndSiblingPreservation() {
  TempDirGuard tmp("store");
  const std::filesystem::path store_path = tmp.dir / "replace_rules.toml";

  ReplaceRulesStore store(store_path);
  const auto init_load = store.load();
  require(init_load.ok && !init_load.file_existed, "initial load failed");

  // Name validation edge cases
  require(!store.validateRuleSetName("").ok, "empty name must be rejected");
  require(!store.validateRuleSetName("   ").ok,
          "whitespace-only name must be rejected");
  require(!store.validateRuleSetName(std::string(kMaxRuleSetNameLength + 1u, 'a'))
               .ok,
          "name > 64 chars must be rejected");
  require(store.validateRuleSetName(std::string(kMaxRuleSetNameLength, 'a')).ok,
          "exact 64-char name must be accepted");
  require(!store.validateRuleSetName("bad/name").ok, "slash must be rejected");
  require(!store.validateRuleSetName("bad\\name").ok,
          "backslash must be rejected");
  require(!store.validateRuleSetName("bad:name").ok, "colon must be rejected");
  require(!store.validateRuleSetName("bad*name").ok,
          "asterisk must be rejected");
  require(store.validateRuleSetName("My_Pack-01").ok,
          "valid ASCII name must be accepted");

  const std::vector<PersistedRuleGroup> rules_otb = {
      PersistedRuleGroup{
          .sources = {{1783u, 1297u}},
          .targets = {{{11498u, 12454u}, kChanceMax}},
      },
  };
  const std::vector<PersistedRuleGroup> rules_proto = {
      PersistedRuleGroup{
          .sources = {{2000u, 0u}},
          .action = RuleAction::Add,
          .targets = {{{2001u, 0u}, 50}},
      },
  };

  require(store.saveRuleSet("Alpha", rules_otb).ok, "saveRuleSet Alpha failed");
  require(store.saveRuleSet("Beta", rules_proto).ok, "saveRuleSet Beta failed");

  // Sibling preservation: saving Beta (no-OTB) MUST NOT alter Alpha's OTB server_id!
  require(store.findRuleSet("Alpha") != nullptr &&
              store.findRuleSet("Alpha")->rules == rules_otb,
          "saving sibling rule set must not alter existing rule set refs");

  // Collision check for Save As vs Rename (Q14 parity fix)
  require(!store.validateRuleSetName("Alpha").ok,
          "duplicate name without ignore_existing must fail");
  require(store.validateRuleSetName("Alpha", "Alpha").ok,
          "ignoring self must pass");
  require(!store.validateRuleSetName("Beta", "Alpha").ok,
          "rename collision with another set must fail");
  require(!store.renameRuleSet("Alpha", "Beta").ok,
          "renameRuleSet onto existing name must fail");
  require(!store.renameRuleSet("Alpha",
                               std::string(kMaxRuleSetNameLength + 1u, 'x'))
               .ok,
          "renameRuleSet > 64 chars must fail (Q14)");

  require(store.renameRuleSet("Alpha", "Gamma").ok,
          "rename Alpha -> Gamma failed");
  require(store.findRuleSet("Alpha") == nullptr, "Alpha should be gone");
  require(store.findRuleSet("Gamma") != nullptr, "Gamma should exist");
  require(store.listRuleSetNames() == std::vector<std::string>({"Beta", "Gamma"}),
          "sorted rule set names mismatch");

  require(store.deleteRuleSet("Beta").ok, "delete Beta failed");
  require(store.listRuleSetNames() == std::vector<std::string>({"Gamma"}),
          "names after delete mismatch");

  // Reload into a fresh store instance from disk to verify persistence.
  ReplaceRulesStore reloaded(store_path);
  const auto rl = reloaded.load();
  require(rl.ok && rl.file_existed, "reload failed");
  require(reloaded.listRuleSetNames() == std::vector<std::string>({"Gamma"}),
          "persisted names mismatch");
  require(reloaded.findRuleSet("Gamma")->rules == rules_otb,
          "persisted Gamma rules mismatch");
}

} // namespace

TME_TEST_MAIN(ReplaceRulesTomlTests) {
  try {
    testV2RoundTripOmissionUnicodePathAndAtomicCleanliness();
    testLegacyV1BackwardCompatibilityAndMigrations();
    testIdResolverCrossClientAndDisambiguation();
    testMissingAndCorruptFileResilience();
    testStoreValidationCrudAndSiblingPreservation();
    std::cout << "ReplaceRulesTomlTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "ReplaceRulesTomlTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
