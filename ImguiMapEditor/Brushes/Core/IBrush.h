#pragma once

#include "BrushId.h"
#include "Domain/Outfit.h"
#include <cstdint>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class Tile;
class Item;
struct Position;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class BrushSettingsService;
class ClientDataService;
namespace Autoborder {
struct AutoborderExperimentalConfig;
} // namespace Autoborder
} // namespace MapEditor::Services

namespace MapEditor::Brushes {

class BrushRegistry;
class IBrush;

// ============================================================================
// Brush Type Enumeration
// ============================================================================

/**
 * Identifies the type of brush for filtering and specialized handling.
 * Extended to include all RME brush types for migration compatibility.
 */
enum class BrushType {
  Raw,            // Single item by ID
  Doodad,         // Decorations with variations/composites
  Ground,         // Ground tiles with auto-bordering
  Wall,           // Wall tiles with alignment
  WallDecoration, // Wall overlay decorations
  Table,          // Table-like objects with alignment
  Carpet,         // Carpet tiles with alignment
  Border,         // Standalone border brush generated from borders.xml
  Door,           // Door items (subset of wall)
  Creature,       // Creature placement
  Spawn,          // Spawn point placement
  House,          // House zone assignment
  HouseExit,      // House exit point
  Waypoint,       // Named waypoints
  TownTemple,     // Town temple position placement / modal pick
  Flag,           // Zone flags (PZ, noPVP, etc.)
  Zone,           // Pluggable zone assignment (Canary / TFS / custom)
  OptionalBorder, // Gravel/mountain optional borders
  Eraser,         // Removes items
  Placeholder     // For missing/undefined brushes
};

enum class BrushActionFamily : uint8_t {
  GroundLike,
  WallLike,
  DoorLike,
  DoodadLike,
  PointLike,
};

enum class CanvasPreviewKind : uint8_t {
  None,
  RawItem,
  Creature,
  Spawn,
  Autoborder,
  Door,
  Doodad,
  Eraser,
  Flag,
  House,
  HouseExit,
  Waypoint,
  TownTemple,
  Zone,
};

struct BrushTraits {
  BrushActionFamily actionFamily = BrushActionFamily::PointLike;
  bool singleTileHistory = false;
  bool supportsGeometricDrag = false;
  bool canSmear = true;
  CanvasPreviewKind previewKind = CanvasPreviewKind::None;
  bool mapScoped = false;
  bool allowsVoidUndraw = false;
  bool requiresCanDrawGate = false;
  bool supportsStructureProtection = false;
};

enum class BrushPreviewKind : uint8_t {
  None,
  ServerItem,
  ClientItem,
  ClientSprite,
  Creature,
  Symbolic,
};

struct BrushPreviewDescriptor {
  BrushPreviewKind kind = BrushPreviewKind::None;
  uint32_t numericId = 0;
  Domain::Outfit outfit {};
  BrushType symbolicType = BrushType::Placeholder;
  std::string label;

  [[nodiscard]] static BrushPreviewDescriptor serverItem(uint32_t itemId) {
    return {.kind = BrushPreviewKind::ServerItem, .numericId = itemId};
  }

  [[nodiscard]] static BrushPreviewDescriptor clientItem(uint32_t clientId) {
    return {.kind = BrushPreviewKind::ClientItem, .numericId = clientId};
  }

  [[nodiscard]] static BrushPreviewDescriptor creature(
      const Domain::Outfit &creatureOutfit) {
    return {.kind = BrushPreviewKind::Creature, .outfit = creatureOutfit};
  }

  [[nodiscard]] static BrushPreviewDescriptor symbolic(BrushType type,
                                                       std::string text = {}) {
    return {.kind = BrushPreviewKind::Symbolic,
            .symbolicType = type,
            .label = std::move(text)};
  }

  [[nodiscard]] bool isExplicit() const {
    return kind != BrushPreviewKind::None;
  }
};

[[nodiscard]] inline BrushPreviewDescriptor
defaultPreviewDescriptor(BrushType type, uint32_t lookId, std::string label) {
  if (lookId != 0) {
    return BrushPreviewDescriptor::serverItem(lookId);
  }
  return BrushPreviewDescriptor::symbolic(type, std::move(label));
}

// ============================================================================
// Draw Context
// ============================================================================

namespace Modifiers {
constexpr uint32_t Shift = 0x0001; // Shift modifier key bitmask
constexpr uint32_t Ctrl = 0x0002;  // Ctrl modifier key bitmask (matches GLFW_MOD_CONTROL)
constexpr uint32_t Alt = 0x0004;   // Alt modifier key bitmask

[[nodiscard]] inline constexpr bool isForcePlace(uint32_t mods) noexcept {
  return (mods & (Modifiers::Alt | Modifiers::Shift)) != 0;
}
} // namespace Modifiers

/**
 * Parameters passed to brush draw operations.
 */
struct DrawContext {
  int variation = 0;       // Which size/variant to use (for alternates)
  uint32_t modifiers = 0;  // Modifier key bitmask (see Modifiers::Alt)
  bool isDragging = false; // Part of a drag stroke
  bool specialAction = false; // wx-style single-tile special click behavior
  bool forcePlace = false; // Ignore blocking/duplicate checks
  bool autoApplyOptionalBorder = false; // GroundBrush Draw only when enabled
  bool protectWalls = false;
  bool protectMountains = false;
  const Services::BrushSettingsService *brushSettings = nullptr;
  const Services::ClientDataService *clientData = nullptr;
  const BrushRegistry *brushRegistry = nullptr;
  mutable std::mt19937 *rng = nullptr;
  BrushId ownerBrushId = InvalidBrushId;
  struct AltGroundReplaceState {
    bool active = false;
    bool emptyOnly = false;
    const class GroundBrush *replaceBrush = nullptr;
    uint16_t replaceRawGroundId = 0;
  };
  mutable AltGroundReplaceState *altReplace = nullptr;
  const Services::Autoborder::AutoborderExperimentalConfig *experimentalConfig =
      nullptr;
  const IBrush *activeStrokeBrush = nullptr;
};

// ============================================================================
// IBrush Interface
// ============================================================================

/**
 * Abstract interface for all brush types.
 *
 * All brushes implement this interface, allowing BrushController to handle
 * them polymorphically. This replaces the old BrushDefinition struct approach.
 *
 * RME Compatibility:
 * - draw() matches RME's Brush::draw()
 * - undraw() matches RME's Brush::undraw()
 * - ownsItem() supports brush-specific erasing behavior
 */
class IBrush {
public:
  virtual ~IBrush() = default;

  // --- Identity -------------------------------------------------------------

  /**
   * Get the brush name (used for lookup and display).
   */
  virtual const std::string &getName() const = 0;

  /**
   * Get the brush type for filtering.
   */
  virtual BrushType getType() const = 0;

  /**
   * Get the preview sprite ID.
   */
  virtual uint32_t getLookId() const = 0;

  /**
   * Get a fallback server item ID suitable for preview/sorting when lookId is 0.
   */
  [[nodiscard]] virtual uint16_t getPreviewItemId() const {
    const uint32_t lookId = getLookId();
    return lookId <= 0xFFFFu ? static_cast<uint16_t>(lookId) : 0u;
  }

  /**
   * Get explicit preview information for palette rendering.
   */
  virtual BrushPreviewDescriptor getPreviewDescriptor() const {
    return defaultPreviewDescriptor(getType(), getLookId(), getName());
  }

  // --- Capabilities ---------------------------------------------------------

  /**
   * Check if the brush can draw at the given position.
   * Override to implement blocking checks, etc.
   */
  virtual bool canDraw(const Domain::ChunkedMap &map,
                       const Domain::Position &pos) const {
    return true;
  }

  /**
   * Whether the brush supports drag-painting.
   */
  virtual bool isDraggable() const { return true; }

  /**
   * Whether this brush should be shown in palette/context-discovery views.
   * Collection brushes and palette-bound brushes may opt in explicitly.
   */
  virtual bool visibleInPalette() const { return false; }

  /**
   * Mark the brush as visible in palette/discovery views.
   */
  virtual void flagAsVisible() {}

  /**
   * Whether this brush belongs to a collection tileset.
   */
  virtual bool hasCollection() const { return false; }

  /**
   * Mark the brush as part of a collection tileset.
   */
  virtual void setCollection() {}

  /**
   * Whether placing this brush should trigger border recalculation.
   */
  virtual bool needsBorderUpdate() const { return false; }

  /**
   * Whether RME Tool Options should expose Preview Border for this brush.
   */
  virtual bool needBorders() const { return false; }

  /**
   * Whether this brush always operates on a single logical placement size.
   */
  [[nodiscard]] virtual bool oneSizeFitsAll() const { return false; }

  /**
   * Static behavioral traits describing stroke family, history scope,
   * geometric drag, smearing, canvas preview kind, and map scoping.
   */
  [[nodiscard]] virtual BrushTraits getTraits() const { return {}; }

  /**
   * Whether drag-smearing applies to this brush.
   */
  [[nodiscard]] virtual bool canSmear() const { return getTraits().canSmear; }

  /**
   * Whether undraw can target a position that currently has no Tile instance
   * (e.g., map-level zone or waypoint records).
   */
  [[nodiscard]] virtual bool
  hasVoidUndrawTarget(const Domain::ChunkedMap & /*map*/,
                      const Domain::Position & /*pos*/) const noexcept {
    return false;
  }

  // --- Variations (for brushes with alternates) -----------------------------

  /**
   * Whether variation increments can advance unbounded (e.g. scatter seeds).
   */
  [[nodiscard]] virtual bool supportsUnboundedVariation() const {
    return false;
  }

  /**
   * Get the number of size variations available.
   * Returns 1 for brushes without alternates.
   */
  virtual size_t getMaxVariation() const { return 1; }

  /**
   * Get the current per-brush variation index.
   */
  [[nodiscard]] virtual size_t getVariation() const { return 0; }

  /**
   * Set the current variation index.
   */
  virtual void setVariation([[maybe_unused]] size_t index) {}

  // --- Core Operations ------------------------------------------------------

  /**
   * Draw the brush at the given tile.
   *
   * @param map The map being modified
   * @param tile The target tile
   * @param ctx Draw parameters (variation, dragging state, etc.)
   * @return true if the map or tile state was mutated
   */
  virtual bool draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                    const DrawContext &ctx) = 0;

  /**
   * Undraw (erase) the brush from the given tile.
   * The brush should remove items it "owns" from the tile.
   *
   * @param map The map being modified
   * @param tile The target tile
   * @return true if the map or tile state was mutated
   */
  virtual bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile) = 0;

  virtual bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                      const DrawContext &ctx) {
    (void)ctx;
    return undraw(map, tile);
  }

  // --- Ownership (for undraw-by-brush-type) ---------------------------------

  /**
   * Check if this brush "owns" the given item.
   * Used by undraw() to determine which items to remove.
   *
   * For raw brushes: item ID matches brush's item ID.
   */
  virtual bool ownsItem(const Domain::Item *item) const { return false; }

  /**
   * Append server item IDs owned/placed by this brush into `out`.
   * Used for decay detection and rich tooltip variant previews.
   */
  virtual void collectOwnedItemIds(
      [[maybe_unused]] std::vector<uint16_t> &out) const {}
};

} // namespace MapEditor::Brushes
