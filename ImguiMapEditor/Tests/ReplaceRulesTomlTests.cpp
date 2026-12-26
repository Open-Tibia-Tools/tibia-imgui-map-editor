#include "Domain/Replace/ReplaceTypes.h"
#include "IO/ReplaceRulesTomlCodec.h"
#include "Services/Replace/ReplaceRulesStore.h"
#include "Utils/PathUtf8.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace {

using MapEditor::Domain::Replace::kChanceMax;
using MapEditor::Domain::Replace::kChanceScale;
using MapEditor::Domain::Replace::kMaxRuleSetNameLength;
using MapEditor::Domain::Replace::kTrashItemId;
using MapEditor::Domain::Replace::ReplacementTarget;
using MapEditor::Domain::Replace::ReplaceRulesDocument;
using MapEditor::Domain::Replace::RuleAction;
using MapEditor::Domain::Replace::RuleGroup;
using MapEditor::Domain::Replace::RuleSet;
using MapEditor::IO::ReplaceRulesTomlCodec;
using MapEditor::Services::Replace::ReplaceRulesStore;
using MapEditor::Utils::toUtf8Path;

void require(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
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

void testRoundTripUnicodePathAndAtomicCleanliness() {
  TempDirGuard tmp("roundtrip");
  // UTF-8 path with Polish diacritics & Japanese characters.
  const std::filesystem::path unicode_dir =
      tmp.dir / toUtf8Path("z\xC3\xB3\xC5\x82\xC4\x87_\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E");
  const std::filesystem::path toml_path = unicode_dir / "replace_rules.toml";

  ReplaceRulesDocument doc;
  doc.schema_version = 1;
  doc.chance_scale = kChanceScale;

  RuleSet zeta;
  zeta.name = "Zeta Empty";

  RuleSet forest;
  forest.name = "Forest Cleanup";
  forest.rules = {
      RuleGroup{
          .sources = {101, 102},
          .targets = {{201, 60}, {202, 40}},
          .action = RuleAction::Replace,
          .remove = false,
      },
      RuleGroup{
          .sources = {305},
          .targets = {{401, 100}},
          .action = RuleAction::Add,
          .remove = false,
      },
      RuleGroup{
          .sources = {4526},
          .targets = {},
          .action = RuleAction::Replace,
          .remove = true,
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

  const auto load_res = ReplaceRulesTomlCodec::loadFromFile(toml_path);
  require(load_res.ok && load_res.file_existed, "loadFromFile failed");
  require(load_res.document.schema_version == 1u, "schema_version mismatch");
  require(load_res.document.chance_scale == kChanceScale, "chance_scale mismatch");
  require(load_res.document.rule_sets.size() == 2u, "expected 2 rule sets");
  require(load_res.document.rule_sets[0].name == "Forest Cleanup",
          "rule sets must be sorted alphabetically");
  require(load_res.document.rule_sets[1].name == "Zeta Empty",
          "second rule set mismatch");
  require(load_res.document.rule_sets[0] == forest,
          "Forest Cleanup round-trip mismatch");
  require(load_res.document.rule_sets[1] == zeta,
          "Zeta Empty round-trip mismatch");
}

void testLegacyMigrationsAndNormalization() {
  TempDirGuard tmp("legacy");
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
        << "  { id = 201, probability = 400 }\n"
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
  require(loaded.document.chance_scale == kChanceScale,
          "chance_scale must normalize to kChanceScale");
  require(loaded.document.rule_sets.size() == 1u,
          "invalid rule set name should be skipped");

  const auto &rs = loaded.document.rule_sets[0];
  require(rs.name == "Legacy Pack", "legacy pack name mismatch");
  require(rs.rules.size() == 2u, "expected 2 rules in legacy pack");

  require(rs.rules[0].sources.size() == 1u && rs.rules[0].sources[0] == 100u,
          "legacy from_id failed to migrate to sources");
  require(rs.rules[0].targets.size() == 2u &&
              rs.rules[0].targets[0].probability == 60 &&
              rs.rules[0].targets[1].probability == 40,
          "chance_scale normalization failed");

  require(rs.rules[1].remove && rs.rules[1].targets.empty(),
          "kTrashItemId target must convert to remove=true with empty targets");
}

void testMissingAndCorruptFileResilience() {
  TempDirGuard tmp("resilience");
  const std::filesystem::path missing_path = tmp.dir / "does_not_exist.toml";
  const auto missing = ReplaceRulesTomlCodec::loadFromFile(missing_path);
  require(missing.ok && !missing.file_existed,
          "missing file must return ok=true, file_existed=false");
  require(missing.document.rule_sets.empty(), "missing file document must be empty");

  const std::filesystem::path corrupt_path = tmp.dir / "corrupt.toml";
  {
    std::ofstream out(corrupt_path, std::ios::binary);
    out << "[[rule_sets]\nname = \"unterminated\n";
  }
  const auto corrupt = ReplaceRulesTomlCodec::loadFromFile(corrupt_path);
  require(!corrupt.ok && corrupt.file_existed && !corrupt.error.empty(),
          "corrupt TOML must return ok=false with descriptive error");
}

void testStoreValidationAndCrud() {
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

  const std::vector<RuleGroup> rules_a = {
      RuleGroup{.sources = {100}, .targets = {{200, kChanceMax}}},
  };
  const std::vector<RuleGroup> rules_b = {
      RuleGroup{.sources = {300}, .targets = {{400, 50}}, .action = RuleAction::Add},
  };

  require(store.saveRuleSet("Alpha", rules_a).ok, "saveRuleSet Alpha failed");
  require(store.saveRuleSet("Beta", rules_b).ok, "saveRuleSet Beta failed");

  // Collision check for Save As vs Rename (Q14 parity fix!)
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

  require(store.renameRuleSet("Alpha", "Gamma").ok, "rename Alpha -> Gamma failed");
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
  require(reloaded.findRuleSet("Gamma")->rules == rules_a,
          "persisted Gamma rules mismatch");
}

} // namespace

int main() {
  try {
    testRoundTripUnicodePathAndAtomicCleanliness();
    testLegacyMigrationsAndNormalization();
    testMissingAndCorruptFileResilience();
    testStoreValidationAndCrud();
    std::cout << "ReplaceRulesTomlTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "ReplaceRulesTomlTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
