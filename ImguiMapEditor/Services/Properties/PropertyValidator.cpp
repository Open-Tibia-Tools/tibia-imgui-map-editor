#include "Services/Properties/PropertyValidator.h"

#include "Domain/ChunkedMap.h"
#include "Domain/FormatRules.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
#include <array>
#include <format>
#include <optional>

namespace MapEditor::Services::Properties::PropertyValidator {

namespace {

void addError(ValidationResult &result, std::string field, std::string title,
              std::string message) {
  result.issues.push_back(PropertyValidationIssue{
      .severity = PropertyValidationIssue::Severity::Error,
      .warning_kind = PropertyValidationIssue::WarningKind::None,
      .field = std::move(field),
      .title = std::move(title),
      .message = std::move(message),
      .confirm_label = {},
      .cancel_label = {},
      .conflict_pos = std::nullopt,
  });
}

void addWarning(ValidationResult &result,
                PropertyValidationIssue::WarningKind kind, std::string field,
                std::string title, std::string message,
                std::string confirm_label, std::string cancel_label,
                std::optional<Domain::Position> conflict_pos = std::nullopt) {
  result.issues.push_back(PropertyValidationIssue{
      .severity = PropertyValidationIssue::Severity::Warning,
      .warning_kind = kind,
      .field = std::move(field),
      .title = std::move(title),
      .message = std::move(message),
      .confirm_label = std::move(confirm_label),
      .cancel_label = std::move(cancel_label),
      .conflict_pos = conflict_pos,
  });
}

[[nodiscard]] std::optional<Domain::Position>
findDuplicateHouseDoorId(const Domain::ChunkedMap &map,
                         const Domain::Tile &current_tile,
                         const Domain::Item &current_item, uint32_t door_id) {
  const Domain::House *house = map.getHouse(current_tile.getHouseId());
  if (!house) {
    return std::nullopt;
  }

  const Domain::Position current_pos = current_tile.getPosition();
  const uint64_t current_id = current_item.getInstanceId();
  std::optional<Domain::Position> best_conflict;

  for (const Domain::Position &pos : house->tiles) {
    const Domain::Tile *other_tile = map.getTile(pos);
    if (!other_tile) {
      continue;
    }

    auto checkItem = [&](const Domain::Item *candidate) {
      if (!candidate || candidate->getDoorId() != door_id) {
        return;
      }
      if (pos == current_pos &&
          (candidate == &current_item ||
           (current_id != 0u && candidate->getInstanceId() == current_id))) {
        return;
      }
      if (!best_conflict.has_value() || pos < *best_conflict) {
        best_conflict = pos;
      }
    };

    checkItem(other_tile->getGround());
    for (const auto &stacked : other_tile->getItems()) {
      checkItem(stacked.get());
    }
  }

  return best_conflict;
}

void validatePodiumData(const Domain::PodiumData &podium,
                        ValidationResult &result) {
  if (podium.direction > static_cast<uint8_t>(kMaxDirection)) {
    addError(result, "podium.direction", "Invalid Podium Direction",
             "Podium direction must be between 0 and 3.");
  }

  const std::array<uint8_t, 8> colors = {
      podium.look_head,  podium.look_body,  podium.look_legs,
      podium.look_feet,  podium.mount_head, podium.mount_body,
      podium.mount_legs, podium.mount_feet,
  };
  const bool any_bad_color = std::any_of(
      colors.begin(), colors.end(),
      [](uint8_t c) noexcept { return c > static_cast<uint8_t>(kMaxOutfitColor); });
  if (any_bad_color) {
    addError(result, "podium.colors", "Invalid Podium Colors",
             std::format("Outfit and mount colors must be between 0 and {}.",
                         kMaxOutfitColor));
  }

  if (podium.look_addon > static_cast<uint8_t>(kMaxOutfitAddon)) {
    addError(result, "podium.addon", "Invalid Podium Addons",
             "Addons value must be between 0 and 3.");
  }
}

} // namespace

ValidationResult validateItemEdit(const Domain::ChunkedMap &map,
                                  const Domain::Tile *tile,
                                  const Domain::Item &item,
                                  const ItemPropertyCapabilities &caps,
                                  const ItemPropertyEdit &edit,
                                  const ItemValidationOptions &options) {
  ValidationResult result{};

  // Unique ID: 0 (unset) or 1000..65535 + optional BE-1 map-wide collision check
  if (edit.unique_id != 0 &&
      (edit.unique_id < static_cast<int32_t>(kMinUniqueId) ||
       edit.unique_id > static_cast<int32_t>(kMaxUniqueId))) {
    addError(result, "unique_id", "Invalid Unique ID",
             "Unique ID must be 0 (unset) or between 1000 and 65535.");
  } else if (edit.unique_id >= static_cast<int32_t>(kMinUniqueId) &&
             edit.unique_id <= static_cast<int32_t>(kMaxUniqueId) &&
             options.uniqueness_index != nullptr &&
             options.uniqueness_index->isBuilt()) {
    const Domain::Position item_pos =
        tile ? tile->getPosition() : Domain::Position{};
    if (const auto conflict = options.uniqueness_index->findConflict(
            static_cast<uint16_t>(edit.unique_id), item_pos,
            item.getInstanceId(), options.excluded_uid_instance_ids)) {
      addWarning(result,
                 PropertyValidationIssue::WarningKind::DuplicateUniqueId,
                 "unique_id", "Duplicate Unique ID",
                 std::format("Unique ID {} is already used at ({}, {}, {}). "
                             "Save anyway?",
                             edit.unique_id, conflict->x, conflict->y,
                             conflict->z),
                 "Save Anyway", "Cancel", *conflict);
    }
  }

  // Action ID: 0 (unset) or 100..65535
  if (edit.action_id != 0 &&
      (edit.action_id < static_cast<int32_t>(kMinActionId) ||
       edit.action_id > static_cast<int32_t>(kMaxActionId))) {
    addError(result, "action_id", "Invalid Action ID",
             "Action ID must be 0 (unset) or between 100 and 65535.");
  }

  // Tier: 0..kMaxItemTier
  if (edit.tier < 0 || edit.tier > kMaxItemTier) {
    addError(result, "tier", "Invalid Tier",
             std::format("Item tier must be between 0 and {}.", kMaxItemTier));
  }

  // House Door ID validation & duplicate warning (only for door_id > 0)
  if (caps.door_id_editable) {
    if (edit.door_id > kMaxDoorId) {
      addError(result, "door_id", "Invalid Door ID",
               "Door ID must be between 0 and 255.");
    } else if (options.warn_duplicate_door_id && edit.door_id > 0u &&
               tile != nullptr && tile->isHouseTile()) {
      if (const auto conflict =
              findDuplicateHouseDoorId(map, *tile, item, edit.door_id)) {
        addWarning(result,
                   PropertyValidationIssue::WarningKind::DuplicateDoorId,
                   "door_id", "Duplicate Door ID",
                   "This door ID conflicts with another door in this house. "
                   "Save anyway?",
                   "Save Anyway", "Cancel", *conflict);
      }
    }
  }

  // Teleport destination validation
  if (caps.is_teleport && edit.teleport_dest.has_value()) {
    const Domain::Position &dest = *edit.teleport_dest;
    if (!Utils::isWithinMapBounds(map, dest) ||
        dest.x > Config::Map::MAX_SIZE || dest.y > Config::Map::MAX_SIZE) {
      addError(result, "teleport_dest", "Invalid Teleport Destination",
               "Teleport destination is outside map bounds.");
    } else {
      const Domain::Tile *dest_tile = map.getTile(dest);
      if (!dest_tile || dest_tile->isBlocking()) {
        addWarning(result,
                   PropertyValidationIssue::WarningKind::InvalidTeleportDest,
                   "teleport_dest", "Invalid Teleport Destination",
                   "This teleport leads nowhere, or to a blocking tile.",
                   "Save Anyway", "Change Destination");
      }
    }
  }

  // Writable / readable text length & target-server byte safety validation
  if (caps.shows_text_section) {
    const auto &ver = map.getVersion();
    const Domain::EffectiveFormatRules fmt_rules = Domain::resolveFormatRules(
        map.getFormatProfile(), nullptr, ver.items_major_version,
        ver.items_minor_version);
    const size_t server_limit =
        (fmt_rules.max_string_bytes < 0xFFFFu)
            ? static_cast<size_t>(fmt_rules.max_string_bytes)
            : (kMaxOtbmTextLength + 1u);
    if (edit.text.size() >= server_limit ||
        edit.text.size() > kMaxOtbmTextLength) {
      addError(result, "text", "Text Too Long",
               std::format("Text exceeds maximum length ({} bytes) for {}.",
                           std::min(kMaxOtbmTextLength, server_limit - 1u),
                           Domain::serverFamilyDisplayName(
                               fmt_rules.server_family)));
    } else if (fmt_rules.warns_on_non_utf8_0xfd &&
               std::any_of(edit.text.begin(), edit.text.end(), [](char c) {
                 return static_cast<uint8_t>(c) >= 0xFDu;
               })) {
      addError(result, "text", "Unsupported Raw Bytes",
               std::format("Text contains raw 0xFD..0xFF bytes which desync {} "
                           "OTBM string loading.",
                           Domain::serverFamilyDisplayName(
                               fmt_rules.server_family)));
    } else if ((caps.can_read_text || caps.can_write_text) &&
               caps.max_text_len > 0u && edit.text.size() > caps.max_text_len) {
      addWarning(result,
                 PropertyValidationIssue::WarningKind::TextExceedsMaxLen,
                 "text", "Text Length Warning",
                 std::format("Text length ({}) exceeds this item's max "
                             "readable length ({}). Save anyway?",
                             edit.text.size(), caps.max_text_len),
                 "Save Anyway", "Cancel");
    }
  }

  // Podium validation
  if (caps.is_podium && edit.podium.has_value()) {
    validatePodiumData(*edit.podium, result);
  }

  return result;
}

ValidationResult validatePodiumRaw(const PodiumRawValues &values) {
  ValidationResult result{};

  if (values.direction < 0 || values.direction > kMaxDirection) {
    addError(result, "podium.direction", "Invalid Podium Direction",
             "Podium direction must be between 0 and 3.");
  }

  if (values.look_type < 0 || values.look_type > kMaxOutfitLook ||
      values.look_mount < 0 || values.look_mount > kMaxOutfitLook) {
    addError(result, "podium.look", "Invalid Podium Look",
             "LookType and Mount must be between 0 and 65535.");
  }

  const std::array<int32_t, 8> colors = {
      values.look_head,  values.look_body,  values.look_legs,
      values.look_feet,  values.mount_head, values.mount_body,
      values.mount_legs, values.mount_feet,
  };
  const bool any_bad_color = std::any_of(
      colors.begin(), colors.end(),
      [](int32_t c) noexcept { return c < 0 || c > kMaxOutfitColor; });
  if (any_bad_color) {
    addError(result, "podium.colors", "Invalid Podium Colors",
             std::format("Outfit and mount colors must be between 0 and {}.",
                         kMaxOutfitColor));
  }

  if (values.look_addon < 0 || values.look_addon > kMaxOutfitAddon) {
    addError(result, "podium.addon", "Invalid Podium Addons",
             "Addons value must be between 0 and 3.");
  }

  return result;
}

ValidationResult validateCreatureEdit(const CreaturePropertyEdit &edit) {
  ValidationResult result{};
  if (edit.spawn_time < Config::Spawn::MIN_SPAWN_TIME ||
      edit.spawn_time > Config::Spawn::MAX_SPAWN_TIME) {
    addError(result, "spawn_time", "Invalid Spawn Time",
             std::format("Spawn time must be between {} and {} seconds.",
                         Config::Spawn::MIN_SPAWN_TIME,
                         Config::Spawn::MAX_SPAWN_TIME));
  }
  if (edit.direction < 0 || edit.direction > kMaxDirection) {
    addError(result, "direction", "Invalid Direction",
             "Direction must be between 0 and 3.");
  }
  if (edit.weight.has_value() &&
      *edit.weight > static_cast<uint32_t>(Config::Spawn::MAX_CREATURE_WEIGHT)) {
    addError(result, "weight", "Invalid Weight",
             std::format("Monster spawn weight must be between 0 and {}.",
                         Config::Spawn::MAX_CREATURE_WEIGHT));
  }
  return result;
}

ValidationResult validateSpawnEdit(const SpawnPropertyEdit &edit,
                                   int32_t max_radius) {
  ValidationResult result{};
  const int32_t effective_max =
      std::max<int32_t>(Config::Spawn::MIN_RADIUS, max_radius);
  if (edit.radius < Config::Spawn::MIN_RADIUS || edit.radius > effective_max) {
    addError(result, "radius", "Invalid Spawn Radius",
             std::format("Spawn radius must be between {} and {}.",
                         Config::Spawn::MIN_RADIUS, effective_max));
  }
  if (edit.npc_radius.has_value()) {
    const int32_t min_npc_r =
        edit.separate_npc_radius ? Config::Spawn::MIN_RADIUS : 0;
    if (*edit.npc_radius < min_npc_r || *edit.npc_radius > effective_max) {
      addError(result, "npc_radius", "Invalid NPC Radius",
               std::format("NPC spawn radius must be between {} and {}.",
                           min_npc_r, effective_max));
    }
  }
  for (size_t i = 0; i < edit.creature_edits.size(); ++i) {
    const auto &entry = edit.creature_edits[i];
    if (entry.marked_for_delete) {
      continue;
    }
    if (entry.spawn_time < Config::Spawn::MIN_SPAWN_TIME ||
        entry.spawn_time > Config::Spawn::MAX_SPAWN_TIME) {
      addError(
          result, std::format("creature_edits[{}]", i),
          "Invalid Creature Spawn Time",
          std::format(
              "Spawn time for '{}' at ({}, {}, {}) must be between {} and {} "
              "seconds.",
              entry.name.empty() ? "Creature" : entry.name, entry.pos.x,
              entry.pos.y, entry.pos.z, Config::Spawn::MIN_SPAWN_TIME,
              Config::Spawn::MAX_SPAWN_TIME));
    }
  }
  return result;
}

} // namespace MapEditor::Services::Properties::PropertyValidator
