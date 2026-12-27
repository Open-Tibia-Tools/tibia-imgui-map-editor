#pragma once

#include "Core/Config.h"
#include "Services/Properties/PropertyTypes.h"
#include <cstdint>
#include <span>

namespace MapEditor::Domain {
class ChunkedMap;
class Item;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Properties {

class PropertyUniquenessIndex;

struct ItemValidationOptions {
  bool warn_duplicate_door_id = true;
  const PropertyUniquenessIndex *uniqueness_index = nullptr;
  std::span<const uint64_t> excluded_uid_instance_ids{};
};

struct PodiumRawValues {
  int32_t direction = 0;
  int32_t look_type = 0;
  int32_t look_mount = 0;
  int32_t look_head = 0;
  int32_t look_body = 0;
  int32_t look_legs = 0;
  int32_t look_feet = 0;
  int32_t look_addon = 0;
  int32_t mount_head = 0;
  int32_t mount_body = 0;
  int32_t mount_legs = 0;
  int32_t mount_feet = 0;
};

namespace PropertyValidator {

/**
 * Pure 1:1 RME Redux item validation + optional BE-1 map-wide UID collision check.
 * - Errors block commit.
 * - Warnings return Pattern A confirm_label / cancel_label pairs where the
 *   right button & Esc ALWAYS stay safe.
 */
[[nodiscard]] ValidationResult validateItemEdit(
    const Domain::ChunkedMap &map, const Domain::Tile *tile,
    const Domain::Item &item, const ItemPropertyCapabilities &caps,
    const ItemPropertyEdit &edit, const ItemValidationOptions &options = {});

/**
 * Validates raw int32_t podium form values before narrowing to Domain::PodiumData
 * (direction 0..3, look/mount 0..65535, colors 0..132, addon 0..3).
 */
[[nodiscard]] ValidationResult
validatePodiumRaw(const PodiumRawValues &values);

[[nodiscard]] ValidationResult
validateCreatureEdit(const CreaturePropertyEdit &edit);

[[nodiscard]] ValidationResult
validateSpawnEdit(const SpawnPropertyEdit &edit,
                  int32_t max_radius = Config::Spawn::MAX_RADIUS);

} // namespace PropertyValidator
} // namespace MapEditor::Services::Properties
