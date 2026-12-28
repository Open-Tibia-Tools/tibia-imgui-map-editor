#pragma once

#include "Core/Config.h"
#include "Domain/FluidColorMap.h"
#include "Domain/Item.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Position.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor::Services::Properties {

inline constexpr uint16_t kMinActionId = 100u;
inline constexpr uint16_t kMaxActionId = 65535u;
inline constexpr uint16_t kMinUniqueId = 1000u;
inline constexpr uint16_t kMaxUniqueId = 65535u;
inline constexpr uint16_t kMinStackCount = 1u;
inline constexpr uint16_t kMaxStackCount = 100u;
inline constexpr uint16_t kMaxClientCharges = 250u;
inline constexpr uint16_t kMaxExtraCharges = 65500u;
inline constexpr uint32_t kMaxDoorId = 255u;
inline constexpr uint32_t kMaxDepotId = 65535u;
inline constexpr int32_t kMaxItemTier = 255;
inline constexpr size_t kMaxOtbmTextLength = 0xFFFEu;
inline constexpr uint16_t kDefaultUnknownContainerVolume = 20u;
inline constexpr int32_t kMaxOutfitLook = 65535;
inline constexpr int32_t kMaxOutfitColor = 132; // 133 Tibia palette colors [0..132]
inline constexpr int32_t kMaxOutfitAddon = 3;
inline constexpr int32_t kMaxDirection = 3;

enum class PropertyTargetKind : uint8_t {
  None = 0,
  Spawn,
  Creature,
  Item,
};

/**
 * Canonical ABA-proof reference to a tile entity or nested container child.
 * - container_path holds ancestor container instance_ids (empty for direct tile items).
 */
struct PropertyTarget {
  PropertyTargetKind kind = PropertyTargetKind::None;
  Domain::Position pos{};
  uint64_t instance_id = 0;
  std::vector<uint64_t> container_path;

  [[nodiscard]] bool isValid() const noexcept {
    return kind != PropertyTargetKind::None && pos.isValid() &&
           instance_id != 0u;
  }

  [[nodiscard]] bool isNestedContainerItem() const noexcept {
    return kind == PropertyTargetKind::Item && !container_path.empty();
  }

  [[nodiscard]] bool operator==(const PropertyTarget &) const noexcept = default;
};

/**
 * Orthogonal, additive capability flags resolved for a single item instance.
 * Multiple capabilities can coexist simultaneously (e.g. Depot + Container + AID/UID).
 */
struct ItemPropertyCapabilities {
  bool is_stackable = false;
  bool is_fluid_container = false;
  bool is_splash = false;
  bool has_charges = false;
  bool is_client_charged = false;
  bool is_extra_charged = false;
  uint16_t max_count_or_charges = kMaxStackCount; // 100 | 250 | 65500
  bool is_depot = false;
  bool is_door = false;
  bool is_real_door = false;
  bool door_id_editable = false; // is_door && is_real_door && tile->isHouseTile()
  bool is_teleport = false;
  bool can_read_text = false;
  bool can_write_text = false;
  bool writable_once = false;
  bool allow_dist_read = false;
  bool shows_text_section = false; // readable || writable || writeOnce || allowDistRead || !text.empty()
  uint16_t max_text_len = 0;
  bool supports_tier = false;
  bool tier_omitted_by_format = false;
  uint8_t classification = 0;
  bool is_podium = false;
  bool podium_omitted_by_format = false;
  std::string podium_omitted_reason;
  uint8_t default_podium_direction = 0;
  Domain::FluidMapping fluid_mapping = Domain::FluidMapping::Tfs;
  bool is_container = false;
  uint16_t container_volume = 0;
  std::vector<uint16_t> rotate_variants; // >= 2 distinct IDs in rotateTo cycle

  [[nodiscard]] bool isFluidOrSplash() const noexcept {
    return is_fluid_container || is_splash;
  }

  [[nodiscard]] bool
  operator==(const ItemPropertyCapabilities &) const noexcept = default;
};

struct ItemPropertyEdit {
  uint16_t server_id = 0; // 0 = unchanged; otherwise target variant in rotate_variants
  int32_t action_id = 0;  // Validated: 0 or 100..65535
  int32_t unique_id = 0; // Validated: 0 or 1000..65535
  int32_t count = 1;     // Stackable count [1..100]
  int32_t charges = 0;   // 0 clears charges (+ normalizes subtype=1)
  int32_t tier = 0;      // Validated: 0..255
  uint32_t depot_id = 0; // 0..65535
  uint16_t fluid_type = 0;
  std::string text;
  std::optional<Domain::Position> teleport_dest; // nullopt clears teleport
  uint32_t door_id = 0;                          // 0..255
  std::optional<Domain::PodiumData> podium;      // nullopt preserves existing podium

  [[nodiscard]] bool
  operator==(const ItemPropertyEdit &) const noexcept = default;
};

struct CreaturePropertyEdit {
  int32_t spawn_time = Config::Spawn::DEFAULT_SPAWN_TIME;
  int32_t direction = 2; // 0=North, 1=East, 2=South, 3=West
  // Split-spawn monsters only (Canary/Crystal): nullopt omits weight attribute
  // (server default 100); values >= 1 control weighted spawn selection.
  std::optional<uint32_t> weight;

  [[nodiscard]] bool
  operator==(const CreaturePropertyEdit &) const noexcept = default;
};

struct SpawnCreatureTimeEntry {
  Domain::Position pos{};
  uint64_t instance_id = 0;
  std::string name;
  bool is_npc = false;
  int32_t spawn_time = Config::Spawn::DEFAULT_SPAWN_TIME;
  int32_t original_spawn_time = Config::Spawn::DEFAULT_SPAWN_TIME;
  bool marked_for_delete = false;

  [[nodiscard]] bool
  operator==(const SpawnCreatureTimeEntry &) const noexcept = default;
};

struct SpawnPropertyEdit {
  int32_t radius = Config::Spawn::MIN_RADIUS;
  // Split-spawn maps only: nullopt preserves existing npc_radius.
  // Unified maps normalize npc_radius to 0 on applied edits.
  std::optional<int32_t> npc_radius;
  bool separate_npc_radius = false;
  std::vector<SpawnCreatureTimeEntry> creature_edits;

  [[nodiscard]] bool
  operator==(const SpawnPropertyEdit &) const noexcept = default;
};

struct MapPropertyEdit {
  std::string description;
  std::string house_file;
  std::string spawn_file;
  std::string monster_file;
  std::string npc_file;
  std::string zone_file;
  std::string waypoint_file;

  Domain::ServerFamily server_family = Domain::ServerFamily::Tfs;
  Domain::OtbmVersion otbm_version = Domain::OtbmVersion::V3;
  bool compress_gzip = false;
  Domain::SpawnStorageMode spawn_mode = Domain::SpawnStorageMode::Unified;
  std::string spawn_codec_id = std::string(Domain::SpawnCodecs::kTfsUnified);
  Domain::ZoneSystemId zone_system_id;
  Domain::FluidMapping fluid_mapping = Domain::FluidMapping::Tfs;
  uint32_t items_major = 0;
  uint32_t items_minor = 0;

  [[nodiscard]] bool
  operator==(const MapPropertyEdit &) const noexcept = default;
};

struct PropertyValidationIssue {
  enum class Severity : uint8_t {
    Error = 0,
    Warning = 1,
  };

  enum class WarningKind : uint8_t {
    None = 0,
    DuplicateDoorId,
    InvalidTeleportDest,
    TextExceedsMaxLen,
    DuplicateUniqueId,
  };

  Severity severity = Severity::Error;
  WarningKind warning_kind = WarningKind::None;
  std::string field;
  std::string title;
  std::string message;
  std::string confirm_label;
  std::string cancel_label;
  std::optional<Domain::Position> conflict_pos;

  [[nodiscard]] bool isError() const noexcept {
    return severity == Severity::Error;
  }

  [[nodiscard]] bool isWarning() const noexcept {
    return severity == Severity::Warning;
  }
};

struct ValidationResult {
  std::vector<PropertyValidationIssue> issues;

  [[nodiscard]] bool isValid() const noexcept { return !hasErrors(); }

  [[nodiscard]] bool hasErrors() const noexcept {
    for (const auto &issue : issues) {
      if (issue.severity == PropertyValidationIssue::Severity::Error) {
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] bool hasConfirmations() const noexcept {
    for (const auto &issue : issues) {
      if (issue.severity == PropertyValidationIssue::Severity::Warning) {
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] const PropertyValidationIssue *firstError() const noexcept {
    for (const auto &issue : issues) {
      if (issue.severity == PropertyValidationIssue::Severity::Error) {
        return &issue;
      }
    }
    return nullptr;
  }
};

struct PropertyApplyResult {
  bool applied = false;
  bool target_missing = false;
  bool rejected_not_pickupable = false;
  std::vector<Domain::Position> mutated_positions;
};

} // namespace MapEditor::Services::Properties
