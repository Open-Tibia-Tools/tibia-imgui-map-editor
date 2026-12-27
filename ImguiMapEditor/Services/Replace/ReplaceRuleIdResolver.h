#pragma once

#include "Domain/Replace/ReplaceTypes.h"

#include <cstddef>
#include <span>
#include <vector>

namespace MapEditor::Domain {
class ItemDefinitionStore;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Replace {

struct ResolvedRuleSetResult {
  std::vector<Domain::Replace::RuleGroup> rules;
  size_t resolved_via_client_id = 0;
  size_t unresolved_items = 0;
};

/**
 * Pure, headless translator between live session RuleGroups (active server_id)
 * and portable PersistedRuleGroups (client_id primary key + optional OTB
 * server_id disambiguator).
 */
class ReplaceRuleIdResolver {
public:
  [[nodiscard]] static std::vector<Domain::Replace::PersistedRuleGroup>
  encodeForPersistence(std::span<const Domain::Replace::RuleGroup> live_rules,
                       const Domain::ItemDefinitionStore *item_store,
                       bool has_otb);

  [[nodiscard]] static ResolvedRuleSetResult resolveForActiveClient(
      std::span<const Domain::Replace::PersistedRuleGroup> persisted,
      const Domain::ItemDefinitionStore *item_store,
      bool has_otb);
};

} // namespace MapEditor::Services::Replace
