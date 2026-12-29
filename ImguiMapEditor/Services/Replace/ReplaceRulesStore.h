#pragma once

#include "Domain/Replace/ReplaceTypes.h"
#include "IO/AtomicFile.h"
#include "IO/ReplaceRulesTomlCodec.h"
#include "Services/StoragePaths.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Services::Replace {

struct RuleSetNameValidation {
  bool ok = false;
  std::string error;
};

/**
 * Manages persisted Replace Tool rule sets stored in `replace_rules.toml`.
 * Provides shared Save-As / Rename name validation and atomic disk updates.
 */
class ReplaceRulesStore {
public:
  explicit ReplaceRulesStore(std::filesystem::path storage_path);
  explicit ReplaceRulesStore(const StoragePaths &storage_paths);

  [[nodiscard]] const std::filesystem::path &getStoragePath() const noexcept {
    return storage_path_;
  }

  [[nodiscard]] bool isLoaded() const noexcept { return loaded_; }
  [[nodiscard]] const Domain::Replace::ReplaceRulesDocument &
  getDocument() const noexcept {
    return document_;
  }

  [[nodiscard]] RuleSetNameValidation validateRuleSetName(
      std::string_view name,
      std::optional<std::string_view> ignore_existing = std::nullopt) const;

  IO::ReplaceRulesLoadResult load();
  [[nodiscard]] IO::AtomicWriteResult save() const;

  [[nodiscard]] std::vector<std::string> listRuleSetNames() const;
  [[nodiscard]] const Domain::Replace::PersistedRuleSet *
  findRuleSet(std::string_view name) const noexcept;

  IO::AtomicWriteResult
  saveRuleSet(std::string_view name,
              std::vector<Domain::Replace::PersistedRuleGroup> rules);

  IO::AtomicWriteResult renameRuleSet(std::string_view old_name,
                                      std::string_view new_name);

  IO::AtomicWriteResult deleteRuleSet(std::string_view name);

private:
  void sortRuleSets();

  std::filesystem::path storage_path_;
  Domain::Replace::ReplaceRulesDocument document_;
  bool loaded_ = false;
};

} // namespace MapEditor::Services::Replace
