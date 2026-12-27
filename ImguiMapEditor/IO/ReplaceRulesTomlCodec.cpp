#include "IO/ReplaceRulesTomlCodec.h"

#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <format>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

#include <spdlog/spdlog.h>
#include <toml++/toml.hpp>

namespace MapEditor::IO {

using Domain::Replace::kChanceMax;
using Domain::Replace::kChanceScale;
using Domain::Replace::kMaxRuleSetNameLength;
using Domain::Replace::kReplaceRulesSchemaVersion;
using Domain::Replace::kTrashItemId;
using Domain::Replace::PersistedItemRef;
using Domain::Replace::PersistedRuleGroup;
using Domain::Replace::PersistedRuleSet;
using Domain::Replace::PersistedTarget;
using Domain::Replace::ReplaceRulesDocument;
using Domain::Replace::RuleAction;

namespace {

[[nodiscard]] bool isAllowedRuleSetChar(char ch) noexcept {
  const bool is_alpha =
      (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
  const bool is_digit = (ch >= '0' && ch <= '9');
  return is_alpha || is_digit || ch == '-' || ch == '_' || ch == ' ';
}

[[nodiscard]] int32_t normalizeProbability(int64_t raw_prob,
                                           int32_t stored_scale) noexcept {
  int64_t scaled = raw_prob;
  if (stored_scale > 0 && stored_scale != kChanceScale) {
    scaled = (raw_prob * static_cast<int64_t>(kChanceScale)) /
             static_cast<int64_t>(stored_scale);
  }
  return static_cast<int32_t>(
      std::clamp<int64_t>(scaled, 0, static_cast<int64_t>(kChanceMax)));
}

[[nodiscard]] RuleAction parseAction(std::string_view value) noexcept {
  if (Utils::equalsIgnoreCaseAscii(value, "add")) {
    return RuleAction::Add;
  }
  return RuleAction::Replace;
}

[[nodiscard]] std::string_view actionToString(RuleAction action) noexcept {
  switch (action) {
  case RuleAction::Add:
    return "add";
  case RuleAction::Replace:
  default:
    return "replace";
  }
}

[[nodiscard]] uint16_t parsePositiveU16(const toml::node_view<const toml::node> &view) noexcept {
  if (const auto val = view.value<int64_t>()) {
    if (*val > 0 &&
        *val <= static_cast<int64_t>(std::numeric_limits<uint16_t>::max())) {
      return static_cast<uint16_t>(*val);
    }
  }
  return 0u;
}

[[nodiscard]] uint16_t parsePositiveU16(const toml::node &node) noexcept {
  if (const auto val = node.value<int64_t>()) {
    if (*val > 0 &&
        *val <= static_cast<int64_t>(std::numeric_limits<uint16_t>::max())) {
      return static_cast<uint16_t>(*val);
    }
  }
  return 0u;
}

[[nodiscard]] uint32_t parsePositiveU32(const toml::node_view<const toml::node> &view) noexcept {
  if (const auto val = view.value<int64_t>()) {
    if (*val > 0 &&
        *val <= static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) {
      return static_cast<uint32_t>(*val);
    }
  }
  return 0u;
}

void appendEscapedTomlString(std::string &out, std::string_view text) {
  out.push_back('"');
  for (const unsigned char uc : text) {
    switch (uc) {
    case '\\':
      out.append("\\\\");
      break;
    case '"':
      out.append("\\\"");
      break;
    case '\b':
      out.append("\\b");
      break;
    case '\t':
      out.append("\\t");
      break;
    case '\n':
      out.append("\\n");
      break;
    case '\f':
      out.append("\\f");
      break;
    case '\r':
      out.append("\\r");
      break;
    default:
      if (uc < 0x20u || uc == 0x7Fu) {
        out.append(std::format("\\u{:04X}", static_cast<unsigned int>(uc)));
      } else {
        out.push_back(static_cast<char>(uc));
      }
      break;
    }
  }
  out.push_back('"');
}

void appendInlineItemRef(std::string &out, const PersistedItemRef &ref) {
  out.append("{ ");
  bool need_comma = false;
  if (ref.client_id > 0u) {
    out.append(std::format("client_id = {}", ref.client_id));
    need_comma = true;
  }
  if (ref.server_id > 0u) {
    if (need_comma) {
      out.append(", ");
    }
    out.append(std::format("server_id = {}", ref.server_id));
  }
  out.append(" }");
}

void appendInlineTarget(std::string &out, const PersistedTarget &target) {
  const int32_t clamped_prob =
      std::clamp<int32_t>(target.probability, 0, kChanceMax);
  out.append("{ ");
  if (target.item.client_id > 0u) {
    out.append(std::format("client_id = {}, ", target.item.client_id));
  }
  if (target.item.server_id > 0u) {
    out.append(std::format("server_id = {}, ", target.item.server_id));
  }
  out.append(std::format("probability = {} }}", clamped_prob));
}

[[nodiscard]] PersistedRuleGroup parseRuleGroup(const toml::table &rule_tbl,
                                                int32_t stored_scale) {
  PersistedRuleGroup group;

  if (const auto *sources_arr = rule_tbl["sources"].as_array()) {
    group.sources.reserve(sources_arr->size());
    for (const auto &node : *sources_arr) {
      if (const auto *src_tbl = node.as_table()) {
        const uint32_t cid = parsePositiveU32((*src_tbl)["client_id"]);
        uint16_t sid = parsePositiveU16((*src_tbl)["server_id"]);
        if (sid == 0u) {
          sid = parsePositiveU16((*src_tbl)["id"]);
        }
        if (cid > 0u || sid > 0u) {
          group.sources.push_back(
              PersistedItemRef{.client_id = cid, .server_id = sid});
        }
      } else if (const uint16_t legacy_sid = parsePositiveU16(node);
                 legacy_sid > 0u) {
        group.sources.push_back(
            PersistedItemRef{.client_id = 0u, .server_id = legacy_sid});
      }
    }
  } else {
    uint16_t legacy_from = parsePositiveU16(rule_tbl["from_id"]);
    if (legacy_from == 0u) {
      legacy_from = parsePositiveU16(rule_tbl["fromId"]);
    }
    if (legacy_from > 0u) {
      group.sources.push_back(
          PersistedItemRef{.client_id = 0u, .server_id = legacy_from});
    }
  }

  if (const auto action_str = rule_tbl["action"].value<std::string>()) {
    group.action = parseAction(*action_str);
  }
  group.remove = rule_tbl["remove"].value_or(false);

  bool saw_trash_target = false;
  if (const auto *targets_arr = rule_tbl["targets"].as_array()) {
    group.targets.reserve(targets_arr->size());
    for (const auto &node : *targets_arr) {
      const auto *target_tbl = node.as_table();
      if (!target_tbl) {
        continue;
      }
      const uint32_t cid = parsePositiveU32((*target_tbl)["client_id"]);
      uint16_t sid = parsePositiveU16((*target_tbl)["server_id"]);
      if (sid == 0u) {
        sid = parsePositiveU16((*target_tbl)["id"]);
      }
      if (cid == 0u && sid == kTrashItemId) {
        saw_trash_target = true;
        continue;
      }
      if (cid == 0u && sid == 0u) {
        continue;
      }
      if (const auto legacy_action =
              (*target_tbl)["action"].value<std::string>()) {
        if (Utils::equalsIgnoreCaseAscii(*legacy_action, "add")) {
          group.action = RuleAction::Add;
        }
      }
      const int64_t raw_prob =
          (*target_tbl)["probability"].value_or<int64_t>(0);
      group.targets.push_back(PersistedTarget{
          .item = PersistedItemRef{.client_id = cid, .server_id = sid},
          .probability = normalizeProbability(raw_prob, stored_scale),
      });
    }
  }

  if (saw_trash_target) {
    group.remove = true;
    group.targets.clear();
  }

  return group;
}

[[nodiscard]] std::string emitDocumentToml(const ReplaceRulesDocument &doc) {
  std::vector<const PersistedRuleSet *> sorted_sets;
  sorted_sets.reserve(doc.rule_sets.size());
  for (const auto &rs : doc.rule_sets) {
    sorted_sets.push_back(&rs);
  }
  std::sort(sorted_sets.begin(), sorted_sets.end(),
            [](const PersistedRuleSet *a, const PersistedRuleSet *b) {
              return a->name < b->name;
            });

  std::string out;
  out.reserve(512u + sorted_sets.size() * 256u);
  out.append(std::format("schema_version = {}\n", kReplaceRulesSchemaVersion));
  out.append(std::format("chance_scale = {}\n", kChanceScale));

  for (const PersistedRuleSet *rs : sorted_sets) {
    if (!rs) {
      continue;
    }
    out.append("\n[[rule_sets]]\nname = ");
    appendEscapedTomlString(out, rs->name);
    out.push_back('\n');

    if (rs->rules.empty()) {
      out.append("rules = []\n");
      continue;
    }

    for (const PersistedRuleGroup &rule : rs->rules) {
      std::vector<PersistedItemRef> valid_sources;
      valid_sources.reserve(rule.sources.size());
      for (const auto &src : rule.sources) {
        if (src.isValid()) {
          valid_sources.push_back(src);
        }
      }
      if (valid_sources.empty()) {
        out.append("\n[[rule_sets.rules]]\nsources = []\n");
      } else {
        out.append("\n[[rule_sets.rules]]\nsources = [ ");
        for (size_t i = 0; i < valid_sources.size(); ++i) {
          if (i > 0) {
            out.append(", ");
          }
          appendInlineItemRef(out, valid_sources[i]);
        }
        out.append(" ]\n");
      }

      out.append(
          std::format("action = \"{}\"\n", actionToString(rule.action)));
      out.append(
          std::format("remove = {}\n", rule.remove ? "true" : "false"));

      std::vector<const PersistedTarget *> valid_targets;
      valid_targets.reserve(rule.targets.size());
      for (const auto &t : rule.targets) {
        if (t.item.isValid()) {
          valid_targets.push_back(&t);
        }
      }

      if (valid_targets.empty()) {
        out.append("targets = []\n");
      } else {
        out.append("targets = [\n");
        for (size_t i = 0; i < valid_targets.size(); ++i) {
          out.append("  ");
          appendInlineTarget(out, *valid_targets[i]);
          if (i + 1u < valid_targets.size()) {
            out.push_back(',');
          }
          out.push_back('\n');
        }
        out.append("]\n");
      }
    }
  }

  return out;
}

} // namespace

bool ReplaceRulesTomlCodec::isValidRuleSetName(std::string_view name) noexcept {
  if (name.empty() || name.size() > kMaxRuleSetNameLength) {
    return false;
  }
  bool has_non_space = false;
  for (const char ch : name) {
    if (!isAllowedRuleSetChar(ch)) {
      return false;
    }
    if (ch != ' ') {
      has_non_space = true;
    }
  }
  return has_non_space;
}

ReplaceRulesLoadResult
ReplaceRulesTomlCodec::loadFromFile(const std::filesystem::path &path) {
  ReplaceRulesLoadResult result;
  const std::string path_utf8 = Utils::fromUtf8Path(path);

  std::error_code ec;
  const bool exists = std::filesystem::exists(path, ec);
  if (ec) {
    result.ok = false;
    result.error =
        std::format("Failed to stat '{}': {}", path_utf8, ec.message());
    spdlog::error("[ReplaceRulesTomlCodec] {}", result.error);
    return result;
  }
  if (!exists) {
    result.ok = true;
    result.file_existed = false;
    return result;
  }

  result.file_existed = true;
  std::ifstream file(path, std::ios::binary);
  if (!file.is_open()) {
    result.ok = false;
    result.error = std::format("Failed to open '{}' for reading.", path_utf8);
    spdlog::error("[ReplaceRulesTomlCodec] {}", result.error);
    return result;
  }

  try {
    const toml::table root = toml::parse(file, path_utf8);

    const int64_t raw_schema = root["schema_version"].value_or<int64_t>(1);
    const int64_t raw_scale =
        root["chance_scale"].value_or<int64_t>(kChanceScale);
    const int32_t stored_scale =
        (raw_scale > 0 &&
         raw_scale <= std::numeric_limits<int32_t>::max())
            ? static_cast<int32_t>(raw_scale)
            : kChanceScale;

    ReplaceRulesDocument doc;
    doc.schema_version =
        (raw_schema > 0 &&
         raw_schema <= std::numeric_limits<uint32_t>::max())
            ? static_cast<uint32_t>(raw_schema)
            : 1u;
    doc.chance_scale = kChanceScale;

    std::unordered_map<std::string, size_t> name_to_index;
    if (const auto *sets_arr = root["rule_sets"].as_array()) {
      doc.rule_sets.reserve(sets_arr->size());
      for (const auto &set_node : *sets_arr) {
        const auto *set_tbl = set_node.as_table();
        if (!set_tbl) {
          continue;
        }
        const auto name_opt = (*set_tbl)["name"].value<std::string>();
        if (!name_opt || !isValidRuleSetName(*name_opt)) {
          spdlog::warn(
              "[ReplaceRulesTomlCodec] Skipping rule set with invalid name in '{}'",
              path_utf8);
          continue;
        }

        PersistedRuleSet rs;
        rs.name = *name_opt;
        if (const auto *rules_arr = (*set_tbl)["rules"].as_array()) {
          rs.rules.reserve(rules_arr->size());
          for (const auto &rule_node : *rules_arr) {
            if (const auto *rule_tbl = rule_node.as_table()) {
              rs.rules.push_back(parseRuleGroup(*rule_tbl, stored_scale));
            }
          }
        }

        if (const auto it = name_to_index.find(rs.name);
            it != name_to_index.end()) {
          spdlog::warn(
              "[ReplaceRulesTomlCodec] Duplicate rule set '{}' in '{}'; keeping latest entry",
              rs.name, path_utf8);
          doc.rule_sets[it->second] = std::move(rs);
        } else {
          name_to_index.emplace(rs.name, doc.rule_sets.size());
          doc.rule_sets.push_back(std::move(rs));
        }
      }
    }

    std::sort(doc.rule_sets.begin(), doc.rule_sets.end(),
              [](const PersistedRuleSet &a, const PersistedRuleSet &b) {
                return a.name < b.name;
              });

    result.document = std::move(doc);
    result.ok = true;
    return result;
  } catch (const toml::parse_error &e) {
    result.ok = false;
    result.error = std::format("TOML parse error in '{}': {}", path_utf8,
                               e.description());
    spdlog::error("[ReplaceRulesTomlCodec] {}", result.error);
    return result;
  } catch (const std::exception &e) {
    result.ok = false;
    result.error =
        std::format("Failed to parse '{}': {}", path_utf8, e.what());
    spdlog::error("[ReplaceRulesTomlCodec] {}", result.error);
    return result;
  }
}

AtomicWriteResult
ReplaceRulesTomlCodec::saveToFile(const std::filesystem::path &path,
                                  const ReplaceRulesDocument &doc) {
  const std::string content = emitDocumentToml(doc);
  return writeFileAtomically(path, content, /*create_backup=*/false);
}

} // namespace MapEditor::IO
