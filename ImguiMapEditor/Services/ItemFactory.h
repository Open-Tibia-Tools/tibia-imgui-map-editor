#pragma once

#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include <cstdint>
#include <memory>
#include <optional>

namespace MapEditor::Services {

struct ItemInitParams {
  std::optional<uint16_t> subtype{};
  std::optional<uint16_t> charges{};
};

class ItemFactory {
public:
  [[nodiscard]] static std::unique_ptr<Domain::Item>
  create(uint16_t server_id, const Domain::ItemType *type,
         ItemInitParams params = {});
};

} // namespace MapEditor::Services
