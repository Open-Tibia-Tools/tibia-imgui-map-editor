#pragma once

#include "IZoneToolBehavior.h"
#include <memory>
#include <string_view>
#include <vector>

namespace MapEditor::Services {

class ZoneToolRegistry {
public:
  ZoneToolRegistry() = default;

  void registerBehavior(std::unique_ptr<IZoneToolBehavior> behavior);

  [[nodiscard]] IZoneToolBehavior *find(std::string_view system_id) noexcept;
  [[nodiscard]] const IZoneToolBehavior *
  find(std::string_view system_id) const noexcept;

  [[nodiscard]] static ZoneToolRegistry createDefault();

private:
  std::vector<std::unique_ptr<IZoneToolBehavior>> behaviors_;
};

} // namespace MapEditor::Services
