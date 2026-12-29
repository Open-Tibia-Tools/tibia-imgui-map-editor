#include "SrvReader.h"
#include "ScriptReader.h"
#include "Utils/PathUtf8.h"
#include <array>
#include <cstdint>
#include <optional>
#include <spdlog/spdlog.h>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace MapEditor {
namespace IO {

namespace {

constexpr std::array<std::pair<std::string_view, Domain::ItemFlag>, 13>
    kSimpleFlagBits = {{
        {"cumulative", Domain::ItemFlag::Stackable},
        {"allowdistread", Domain::ItemFlag::AllowDistRead},
        {"text", Domain::ItemFlag::CanReadText},
        {"write", Domain::ItemFlag::CanWriteText | Domain::ItemFlag::CanReadText},
        {"writeonce",
         Domain::ItemFlag::WriteOnce | Domain::ItemFlag::CanReadText},
        {"unpass", Domain::ItemFlag::Unpassable},
        {"unthrow", Domain::ItemFlag::BlockMissiles},
        {"avoid", Domain::ItemFlag::BlockPathfinder},
        {"take", Domain::ItemFlag::Pickupable},
        {"hang", Domain::ItemFlag::IsHangable},
        {"hooksouth", Domain::ItemFlag::HookSouth},
        {"hookeast", Domain::ItemFlag::HookEast},
        {"rotate", Domain::ItemFlag::Rotatable},
    }};

constexpr std::array<std::pair<std::string_view, Domain::ItemGroup>, 9>
    kGroupFlags = {{
        {"bank", Domain::ItemGroup::Ground},
        {"container", Domain::ItemGroup::Container},
        {"key", Domain::ItemGroup::Key},
        {"door", Domain::ItemGroup::Door},
        {"fluidcontainer", Domain::ItemGroup::Fluid},
        {"splash", Domain::ItemGroup::Splash},
        {"magicfield", Domain::ItemGroup::MagicField},
        {"weapon", Domain::ItemGroup::Weapon},
        {"armor", Domain::ItemGroup::Armor},
    }};

constexpr std::array<std::pair<std::string_view, Domain::ItemTypeEnum>, 3>
    kItemTypeFlags = {{
        {"bed", Domain::ItemTypeEnum::Bed},
        {"depotlocker", Domain::ItemTypeEnum::Depot},
        {"mailbox", Domain::ItemTypeEnum::Mailbox},
    }};

void applySrvFlag(ServerItemFragment &item, std::string_view flag) {
  for (const auto &[name, bit] : kSimpleFlagBits) {
    if (flag == name) {
      item.flags |= bit;
      return;
    }
  }
  for (const auto &[name, group] : kGroupFlags) {
    if (flag == name) {
      item.group = group;
      return;
    }
  }
  for (const auto &[name, itemType] : kItemTypeFlags) {
    if (flag == name) {
      item.item_type = itemType;
      return;
    }
  }

  if (flag == "unmove") {
    item.flags &= ~Domain::ItemFlag::Moveable;
  } else if (flag == "clip") {
    item.top_order = 1;
    item.flags |= Domain::ItemFlag::AlwaysOnBottom;
  } else if (flag == "bottom") {
    item.top_order = 2;
    item.flags |= Domain::ItemFlag::AlwaysOnBottom;
  } else if (flag == "top") {
    item.top_order = 3;
    item.flags |= Domain::ItemFlag::AlwaysOnBottom;
  } else if (flag == "chest") {
    item.group = Domain::ItemGroup::Container;
    item.volume = 1;
  } else if (flag == "rune") {
    item.item_type = Domain::ItemTypeEnum::Rune;
    item.flags |= Domain::ItemFlag::ClientCharges;
  }
}

void parseSrvFlagsBlock(ScriptReader &script, ServerItemFragment &item) {
  script.readSymbol('{');

  while (true) {
    script.nextToken();

    if (script.token == TokenType::EndOfFile ||
        (script.token == TokenType::Special && script.getSpecial() == '}')) {
      break;
    }

    if (script.token == TokenType::Identifier) {
      applySrvFlag(item, script.getIdentifier());
    }
  }
}

void parseSrvAttributesBlock(ScriptReader &script, ServerItemFragment &item) {
  script.readSymbol('{');

  while (true) {
    script.nextToken();

    if (script.token == TokenType::EndOfFile ||
        (script.token == TokenType::Special && script.getSpecial() == '}')) {
      break;
    }

    if (script.token == TokenType::Identifier) {
      const std::string attr = script.getIdentifier();
      script.readSymbol('=');

      if (attr == "capacity") {
        item.volume = static_cast<uint16_t>(script.readNumber());
      } else if (attr == "weight") {
        item.weight = static_cast<float>(script.readNumber());
      } else if (attr == "rotatetarget") {
        item.rotateTo = static_cast<uint16_t>(script.readNumber());
      } else if (attr == "maxlength") {
        item.maxTextLen = static_cast<uint16_t>(script.readNumber());
      } else if (attr == "attack") {
        item.attack = static_cast<int16_t>(script.readNumber());
      } else if (attr == "defense") {
        item.defense = static_cast<int16_t>(script.readNumber());
      } else if (attr == "armorvalue") {
        item.armor = static_cast<int16_t>(script.readNumber());
      } else if (attr == "totaluses") {
        item.charges = static_cast<uint32_t>(script.readNumber());
      } else if (attr == "disguisetarget") {
        item.disguise_target = static_cast<uint16_t>(script.readNumber());
      } else {
        // Skip unknown attributes - read value
        script.nextToken();
      }
    }
  }
}

void skipBracedBlock(ScriptReader &script) {
  script.readSymbol('{');
  int depth = 1;
  while (depth > 0) {
    script.nextToken();
    if (script.token == TokenType::Special) {
      if (script.getSpecial() == '{') {
        ++depth;
      } else if (script.getSpecial() == '}') {
        --depth;
      }
    }
    if (script.token == TokenType::EndOfFile) {
      break;
    }
  }
}

void applyDisguiseMappings(std::vector<ServerItemFragment> &items) {
  std::unordered_map<uint16_t, size_t> id_to_index;
  id_to_index.reserve(items.size());
  for (size_t index = 0; const auto &item : items) {
    id_to_index[static_cast<uint16_t>(item.server_id)] = index++;
  }

  int disguise_count = 0;
  for (auto &item : items) {
    if (item.disguise_target > 0) {
      if (const auto it = id_to_index.find(item.disguise_target);
          it != id_to_index.end()) {
        // Copy client_id from target item to use its appearance
        item.client_id = items[it->second].client_id;
        ++disguise_count;
      } else {
        spdlog::warn(
            "SrvReader: Item {} has DisguiseTarget={} but target not found",
            item.server_id, item.disguise_target);
      }
    }
  }

  if (disguise_count > 0) {
    spdlog::info("SrvReader: Applied {} disguise mappings", disguise_count);
  }
}

} // namespace

SrvResult SrvReader::read(const std::filesystem::path &path) {
  SrvResult result;

  ScriptReader script;
  if (!script.open(path)) {
    result.error = "Failed to open file: " + Utils::fromUtf8Path(path);
    return result;
  }

  std::optional<ServerItemFragment> currentItem;
  uint16_t maxItemId = 0;

  while (true) {
    script.nextToken();

    if (script.token == TokenType::EndOfFile) {
      break;
    }

    if (script.token != TokenType::Identifier) {
      script.error("Identifier expected");
      result.error = "Parse error: identifier expected";
      return result;
    }

    const std::string identifier = script.getIdentifier();
    script.readSymbol('=');

    if (identifier == "typeid") {
      if (currentItem && currentItem->server_id > 0) {
        result.items.push_back(std::move(*currentItem));
      }

      currentItem.emplace();
      const uint16_t id = static_cast<uint16_t>(script.readNumber());
      currentItem->server_id = id;
      currentItem->client_id = id; // SRV format: server_id == client_id
      // Items are moveable by default in SRV unless marked unmove
      currentItem->flags = Domain::ItemFlag::Moveable;

      if (id > maxItemId) {
        maxItemId = id;
      }
    } else if (identifier == "name") {
      if (currentItem) {
        currentItem->name = script.readString();
      }
    } else if (identifier == "description") {
      if (currentItem) {
        currentItem->description = script.readString();
      }
    } else if (identifier == "flags") {
      if (!currentItem) continue;
      parseSrvFlagsBlock(script, *currentItem);
    } else if (identifier == "attributes") {
      if (!currentItem) continue;
      parseSrvAttributesBlock(script, *currentItem);
    } else if (identifier == "magicfield") {
      // Skip magicfield blocks - not needed for editor
      skipBracedBlock(script);
    }
  }

  if (currentItem && currentItem->server_id > 0) {
    result.items.push_back(std::move(*currentItem));
  }

  script.close();

  spdlog::info("SrvReader: Loaded {} items from SRV (max id: {})",
               result.items.size(), maxItemId);

  applyDisguiseMappings(result.items);

  result.success = true;
  return result;
}

} // namespace IO
} // namespace MapEditor
