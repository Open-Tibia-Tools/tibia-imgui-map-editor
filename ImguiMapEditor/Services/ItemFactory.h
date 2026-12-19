#pragma once

#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include <cstdint>
#include <memory>
#include <optional>

namespace MapEditor::Services {

class ItemFactory {
public:
  [[nodiscard]] static std::unique_ptr<Domain::Item>
  create(uint16_t server_id, const Domain::ItemType *type,
         std::optional<uint16_t> subtype = std::nullopt);
};

} // namespace MapEditor::Services
