#pragma once

#include "Domain/Replace/ReplaceTypes.h"
#include "IO/AtomicFile.h"

#include <filesystem>
#include <string>
#include <string_view>

namespace MapEditor::IO {

struct ReplaceRulesLoadResult {
  bool ok = true;
  bool file_existed = false;
  Domain::Replace::ReplaceRulesDocument document;
  std::string error;
};

/**
 * Pure IO codec for reading and atomically writing `replace_rules.toml`.
 */
class ReplaceRulesTomlCodec {
public:
  [[nodiscard]] static ReplaceRulesLoadResult
  loadFromFile(const std::filesystem::path &path);

  [[nodiscard]] static AtomicWriteResult
  saveToFile(const std::filesystem::path &path,
             const Domain::Replace::ReplaceRulesDocument &doc);

  [[nodiscard]] static bool
  isValidRuleSetName(std::string_view name) noexcept;
};

} // namespace MapEditor::IO
