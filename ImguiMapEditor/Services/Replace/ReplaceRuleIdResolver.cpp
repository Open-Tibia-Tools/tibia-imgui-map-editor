#include "Services/Replace/ReplaceRuleIdResolver.h"

#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <unordered_set>

namespace MapEditor::Services::Replace {

using Domain::ItemDefinitionStore;
using Domain::ItemType;
using Domain::Replace::kChanceMax;
using Domain::Replace::PersistedItemRef;
using Domain::Replace::PersistedRuleGroup;
using Domain::Replace::PersistedTarget;
using Domain::Replace::ReplacementTarget;
using Domain::Replace::RuleGroup;

namespace {

constexpr uint32_t kMaxServerId = std::numeric_limits<uint16_t>::max();

[[nodiscard]] PersistedItemRef
encodeItemId(uint16_t sid, const ItemDefinitionStore *item_store,
             bool has_otb) noexcept {
  if (sid == 0u) {
    return {};
  }
  if (item_store) {
    if (const ItemType *def = item_store->getItemTypeByServerId(sid);
        def && def->client_id > 0u) {
      return PersistedItemRef{
          .client_id = def->client_id,
          .server_id = has_otb ? sid : uint16_t{0u},
      };
    }
  }
  return PersistedItemRef{.client_id = 0u, .server_id = sid};
}

[[nodiscard]] uint16_t
resolveItemRef(const PersistedItemRef &ref,
               const ItemDefinitionStore *item_store, bool has_otb,
               size_t &resolved_via_client_id,
               size_t &unresolved_items) noexcept {
  if (!item_store) {
    if (ref.server_id != 0u) {
      return ref.server_id;
    }
    if (ref.client_id > 0u && ref.client_id <= kMaxServerId) {
      return static_cast<uint16_t>(ref.client_id);
    }
    ++unresolved_items;
    return 0u;
  }

  if (ref.client_id > 0u) {
    if (has_otb && ref.server_id > 0u) {
      if (const ItemType *exact =
              item_store->getItemTypeByServerId(ref.server_id);
          exact && exact->client_id == ref.client_id) {
        return ref.server_id;
      }
    }
    if (const ItemType *by_cid =
            item_store->getItemTypeByClientId(ref.client_id);
        by_cid && by_cid->server_id > 0u && by_cid->server_id <= kMaxServerId) {
      const uint16_t resolved_sid = static_cast<uint16_t>(by_cid->server_id);
      if (ref.server_id == 0u || resolved_sid != ref.server_id) {
        ++resolved_via_client_id;
      }
      return resolved_sid;
    }
    ++unresolved_items;
    return 0u;
  }

  if (ref.server_id > 0u) {
    if (item_store->getItemTypeByServerId(ref.server_id) != nullptr) {
      return ref.server_id;
    }
    ++unresolved_items;
    return 0u;
  }

  ++unresolved_items;
  return 0u;
}

} // namespace

std::vector<PersistedRuleGroup> ReplaceRuleIdResolver::encodeForPersistence(
    std::span<const RuleGroup> live_rules,
    const ItemDefinitionStore *item_store, bool has_otb) {
  std::vector<PersistedRuleGroup> out;
  out.reserve(live_rules.size());

  for (const RuleGroup &rule : live_rules) {
    PersistedRuleGroup pg;
    pg.action = rule.action;
    pg.remove = rule.remove;

    pg.sources.reserve(rule.sources.size());
    for (const uint16_t sid : rule.sources) {
      if (const PersistedItemRef ref = encodeItemId(sid, item_store, has_otb);
          ref.isValid()) {
        pg.sources.push_back(ref);
      }
    }

    pg.targets.reserve(rule.targets.size());
    for (const ReplacementTarget &t : rule.targets) {
      if (const PersistedItemRef ref = encodeItemId(t.id, item_store, has_otb);
          ref.isValid()) {
        pg.targets.push_back(PersistedTarget{
            .item = ref,
            .probability = std::clamp<int32_t>(t.probability, 0, kChanceMax),
        });
      }
    }

    out.push_back(std::move(pg));
  }

  return out;
}

ResolvedRuleSetResult ReplaceRuleIdResolver::resolveForActiveClient(
    std::span<const PersistedRuleGroup> persisted,
    const ItemDefinitionStore *item_store, bool has_otb) {
  ResolvedRuleSetResult result;
  result.rules.reserve(persisted.size());

  for (const PersistedRuleGroup &pg : persisted) {
    RuleGroup group;
    group.action = pg.action;
    group.remove = pg.remove;

    std::unordered_set<uint16_t> seen_sources;
    seen_sources.reserve(pg.sources.size());
    group.sources.reserve(pg.sources.size());
    for (const PersistedItemRef &src_ref : pg.sources) {
      const uint16_t sid =
          resolveItemRef(src_ref, item_store, has_otb,
                         result.resolved_via_client_id,
                         result.unresolved_items);
      if (sid != 0u && seen_sources.insert(sid).second) {
        group.sources.push_back(sid);
      }
    }

    group.targets.reserve(pg.targets.size());
    for (const PersistedTarget &pt : pg.targets) {
      const uint16_t sid =
          resolveItemRef(pt.item, item_store, has_otb,
                         result.resolved_via_client_id,
                         result.unresolved_items);
      if (sid == 0u) {
        continue;
      }
      const int32_t prob = std::clamp<int32_t>(pt.probability, 0, kChanceMax);
      const auto existing =
          std::find_if(group.targets.begin(), group.targets.end(),
                       [sid](const ReplacementTarget &t) { return t.id == sid; });
      if (existing != group.targets.end()) {
        existing->probability =
            std::clamp<int32_t>(existing->probability + prob, 0, kChanceMax);
      } else {
        group.targets.push_back(ReplacementTarget{.id = sid, .probability = prob});
      }
    }

    if (group.sources.empty() && group.targets.empty() &&
        (!pg.sources.empty() || !pg.targets.empty())) {
      continue;
    }

    result.rules.push_back(std::move(group));
  }

  return result;
}

} // namespace MapEditor::Services::Replace
