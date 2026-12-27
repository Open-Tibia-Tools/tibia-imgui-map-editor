#include "Services/Replace/ReplaceRulesStore.h"

#include "Services/StoragePaths.h"

#include <algorithm>
#include <format>
#include <utility>

namespace MapEditor::Services::Replace {

using Domain::Replace::kMaxRuleSetNameLength;
using Domain::Replace::kReplaceRulesSchemaVersion;
using Domain::Replace::PersistedRuleGroup;
using Domain::Replace::PersistedRuleSet;
using Domain::Replace::ReplaceRulesDocument;

ReplaceRulesStore::ReplaceRulesStore()
    : storage_path_(StoragePaths::getReplaceRulesTomlPath()) {}

ReplaceRulesStore::ReplaceRulesStore(std::filesystem::path storage_path)
    : storage_path_(std::move(storage_path)) {}

void ReplaceRulesStore::setStoragePath(std::filesystem::path path) {
  storage_path_ = std::move(path);
  loaded_ = false;
}

RuleSetNameValidation ReplaceRulesStore::validateRuleSetName(
    std::string_view name,
    std::optional<std::string_view> ignore_existing) const {
  if (name.empty()) {
    return {.ok = false, .error = "Rule set name cannot be empty."};
  }
  if (name.size() > kMaxRuleSetNameLength) {
    return {
        .ok = false,
        .error = std::format("Rule set name cannot exceed {} characters.",
                             kMaxRuleSetNameLength),
    };
  }
  if (!IO::ReplaceRulesTomlCodec::isValidRuleSetName(name)) {
    return {
        .ok = false,
        .error =
            "Rule set name may only contain ASCII letters, digits, spaces, '-' and '_'.",
    };
  }
  for (const PersistedRuleSet &rs : document_.rule_sets) {
    if (ignore_existing.has_value() && rs.name == *ignore_existing) {
      continue;
    }
    if (rs.name == name) {
      return {
          .ok = false,
          .error = std::format("A rule set named '{}' already exists.", name),
      };
    }
  }
  return {.ok = true, .error = {}};
}

IO::ReplaceRulesLoadResult ReplaceRulesStore::load() {
  auto result = IO::ReplaceRulesTomlCodec::loadFromFile(storage_path_);
  if (result.ok) {
    document_ = result.document;
    sortRuleSets();
    loaded_ = true;
  }
  return result;
}

IO::AtomicWriteResult ReplaceRulesStore::save() const {
  return IO::ReplaceRulesTomlCodec::saveToFile(storage_path_, document_);
}

std::vector<std::string> ReplaceRulesStore::listRuleSetNames() const {
  std::vector<std::string> names;
  names.reserve(document_.rule_sets.size());
  for (const PersistedRuleSet &rs : document_.rule_sets) {
    names.push_back(rs.name);
  }
  return names;
}

const PersistedRuleSet *
ReplaceRulesStore::findRuleSet(std::string_view name) const noexcept {
  for (const PersistedRuleSet &rs : document_.rule_sets) {
    if (rs.name == name) {
      return &rs;
    }
  }
  return nullptr;
}

IO::AtomicWriteResult
ReplaceRulesStore::saveRuleSet(std::string_view name,
                               std::vector<PersistedRuleGroup> rules) {
  const auto validation = validateRuleSetName(name, name);
  if (!validation.ok) {
    return {.ok = false, .error = validation.error};
  }

  ReplaceRulesDocument next_doc = document_;
  next_doc.schema_version = kReplaceRulesSchemaVersion;
  auto it = std::find_if(
      next_doc.rule_sets.begin(), next_doc.rule_sets.end(),
      [name](const PersistedRuleSet &rs) { return rs.name == name; });
  if (it != next_doc.rule_sets.end()) {
    it->rules = std::move(rules);
  } else {
    next_doc.rule_sets.push_back(PersistedRuleSet{
        .name = std::string(name),
        .rules = std::move(rules),
    });
  }
  std::sort(next_doc.rule_sets.begin(), next_doc.rule_sets.end(),
            [](const PersistedRuleSet &a, const PersistedRuleSet &b) {
              return a.name < b.name;
            });

  const auto write_res =
      IO::ReplaceRulesTomlCodec::saveToFile(storage_path_, next_doc);
  if (write_res.ok) {
    document_ = std::move(next_doc);
    loaded_ = true;
  }
  return write_res;
}

IO::AtomicWriteResult
ReplaceRulesStore::renameRuleSet(std::string_view old_name,
                                 std::string_view new_name) {
  const auto existing_it = std::find_if(
      document_.rule_sets.begin(), document_.rule_sets.end(),
      [old_name](const PersistedRuleSet &rs) { return rs.name == old_name; });
  if (existing_it == document_.rule_sets.end()) {
    return {.ok = false,
            .error = std::format("Rule set '{}' does not exist.", old_name)};
  }

  const auto validation = validateRuleSetName(new_name, old_name);
  if (!validation.ok) {
    return {.ok = false, .error = validation.error};
  }

  if (old_name == new_name) {
    return {.ok = true, .error = {}};
  }

  ReplaceRulesDocument next_doc = document_;
  next_doc.schema_version = kReplaceRulesSchemaVersion;
  const size_t idx =
      static_cast<size_t>(std::distance(document_.rule_sets.begin(), existing_it));
  next_doc.rule_sets[idx].name = std::string(new_name);
  std::sort(next_doc.rule_sets.begin(), next_doc.rule_sets.end(),
            [](const PersistedRuleSet &a, const PersistedRuleSet &b) {
              return a.name < b.name;
            });

  const auto write_res =
      IO::ReplaceRulesTomlCodec::saveToFile(storage_path_, next_doc);
  if (write_res.ok) {
    document_ = std::move(next_doc);
    loaded_ = true;
  }
  return write_res;
}

IO::AtomicWriteResult ReplaceRulesStore::deleteRuleSet(std::string_view name) {
  const auto existing_it = std::find_if(
      document_.rule_sets.begin(), document_.rule_sets.end(),
      [name](const PersistedRuleSet &rs) { return rs.name == name; });
  if (existing_it == document_.rule_sets.end()) {
    return {.ok = false,
            .error = std::format("Rule set '{}' does not exist.", name)};
  }

  ReplaceRulesDocument next_doc = document_;
  next_doc.schema_version = kReplaceRulesSchemaVersion;
  const size_t idx =
      static_cast<size_t>(std::distance(document_.rule_sets.begin(), existing_it));
  next_doc.rule_sets.erase(next_doc.rule_sets.begin() +
                           static_cast<ptrdiff_t>(idx));

  const auto write_res =
      IO::ReplaceRulesTomlCodec::saveToFile(storage_path_, next_doc);
  if (write_res.ok) {
    document_ = std::move(next_doc);
    loaded_ = true;
  }
  return write_res;
}

void ReplaceRulesStore::sortRuleSets() {
  std::sort(document_.rule_sets.begin(), document_.rule_sets.end(),
            [](const PersistedRuleSet &a, const PersistedRuleSet &b) {
              return a.name < b.name;
            });
}

} // namespace MapEditor::Services::Replace
