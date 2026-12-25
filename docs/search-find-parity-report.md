# Search & Find — RME Redux Parity Report

## Reference
- **Authoritative RME Redux Reference**: `E:\Github\REDUX-WX` @ commit `7ee36a61` (branch `refactor/pre-migration-option-b`; byte-identical Search C++ files to `RME-QT-REWRITE` @ `7ee36a61`).
  - Menu & command wiring: `data/menubar.xml`, `source/core/commands/command_spec.cpp`, `source/ui/main_menubar.cpp`, `source/ui/menubar/search_handler.cpp`, `source/ui/menubar/navigation_menu_handler.cpp`, `source/ui/managers/search_manager.cpp`
  - Search engine & Missing Ground: `source/editor/operations/search_query.h/.cpp`, `source/map/missing_ground.h`, `source/map/missing_ground_tile.cpp`
  - `FindItemDialog`: `source/core/models/find_item_window_model.h/.cpp`, `source/ui/find_item_window.h/.cpp`, `source/ui/find_item_window_views.cpp`, `source/palette/controls/tileset_grid_toolbar.cpp`
  - `SearchResultWindow`: `source/core/models/search_result_model.h/.cpp`, `source/core/models/search_card_metrics.h`, `source/core/models/container_card_slots.h`, `source/rendering/nvg/search_card_drawer.cpp`, `source/ui/result_window.cpp`
  - Reference unit tests: `tests/test_search_missing_ground.cpp`, `tests/test_missing_ground.cpp`, `tests/test_container_card_slots.cpp`
- **Target Modules in TME (`ImguiMapEditor/`)**:
  - **Domain & Metadata**: `Domain/ItemType.h`, `Domain/HotkeyActionIds.h`, `Domain/Search/SearchTypes.h`, `Domain/Search/FindItemFilter.h`, `Domain/Search/SearchSessionState.h`, `Domain/Search/MissingGroundRules.h`
  - **IO & Resolver Fixes (Wave 0)**: `IO/Loader/SourceFragments.h`, `IO/ItemXmlReader.cpp`, `IO/SrvReader.cpp`, `IO/Readers/DatReaderBase.cpp`, `IO/Protobuf/ProtobufToDatConverter.cpp`, `Services/ItemDefinitionResolver.cpp`, `Services/ClientDataService.h/.cpp`, `Services/ClientDataServiceCreatures.cpp`, `Services/ClientDataServiceProtobuf.cpp`
  - **Services**: `Services/Search/MissingGroundClassifier.h/.cpp`, `Services/Search/MapSearchScanner.h/.cpp`, `Services/Search/ItemCatalogService.h/.cpp`, `Services/Search/SearchResultProjector.h/.cpp`, `Services/Search/SearchResultLiveTracker.h/.cpp`, `Services/Search/SearchSelectionOps.h`, `Services/Map/ItemPropertyClearService.h/.cpp`, `Services/AppSettings.h/.cpp`, `Services/HotkeyRegistry.cpp`
  - **Controllers**: `Controllers/SearchController.h/.cpp`, `Controllers/HotkeyController.h/.cpp`, `Controllers/WorkspaceController.h/.cpp`
  - **UI & Presentation**: `UI/Widgets/Search/SearchSlotBadges.h/.cpp`, `UI/Widgets/Search/SearchResultCardRenderer.h/.cpp`, `UI/Widgets/Search/FindItemResultsView.h/.cpp`, `UI/Widgets/Search/SearchResultsContextMenus.h/.cpp`, `UI/Dialogs/Search/FindItemDialog.h/.cpp`, `UI/Panels/SearchResultsPanel.h/.cpp`, `UI/Map/MapViewCamera.h/.cpp`, `UI/Map/MapPanel.h/.cpp`, `UI/Map/MapPanelInput.cpp`, `Presentation/MenuBar.h`, `Presentation/MenuBarActions.cpp`, `Presentation/Dialogs/SearchClearConfirmController.h/.cpp`, `Presentation/Overlays/SilhouetteImGuiBridge.h/.cpp`, `Presentation/Overlays/SearchTargetPulseOverlay.h/.cpp`, `Presentation/Overlays/OverlayManager.h/.cpp`
  - **Application Wiring & Data**: `Application/EditorSession.h`, `Application/DialogContainer.h`, `Application/UIComponentContainer.h`, `Application/UIFactory.cpp`, `Application/CallbackMediator.h/.cpp`, `Application/CallbackMediatorUi.cpp`, `Application/SearchMediator.h/.cpp`, `Application/Selection/SearchTargetSilhouetteBuilder.h/.cpp`, `Application/Frame/RenderOrchestrator.h/.cpp`, `Application.h/.cpp`, `data/menubar.toml`, `data/hotkeys.toml`

---

## Behavioral Contract

### 1. Menu Entry Points & Hotkey Contract (10 + 10 Symmetry)

#### A. `Search` Menu (enabled when `hasSession == true`)
| # | Label | Default Hotkey | Action ID (`menubar.toml`) | Category / Query Title |
| --- | --- | --- | --- | --- |
| 1 | `Find Item...` | `Ctrl+F` | `FIND_ITEM` | Opens `FindItemDialog("Search for Item", only_pickupables=false, ActionSet::SearchAndSelect, DefaultAction::SearchMap, include_creatures=true)` |
| 2 | `Find Unique` | *(none)* | `SEARCH_ON_MAP_UNIQUE` | `SearchCategory::UniqueId`, `"Find Unique ID (Map)"` |
| 3 | `Find Action` | *(none)* | `SEARCH_ON_MAP_ACTION` | `SearchCategory::ActionId`, `"Find Action ID (Map)"` |
| 4 | `Find Container` | *(none)* | `SEARCH_ON_MAP_CONTAINER` | `SearchCategory::Container`, `"Find Containers (Map)"` |
| 5 | `Find Writeable` | *(none)* | `SEARCH_ON_MAP_WRITEABLE` | `SearchCategory::Writeable`, `"Find Writeables (Map)"` |
| 6 | `Find Teleports` | *(none)* | `SEARCH_ON_MAP_TELEPORT` | `SearchCategory::Teleport`, `"Find Teleports (Map)"` |
| 7 | `Find Creatures` | *(none)* | `SEARCH_ON_MAP_CREATURE` | `SearchCategory::Creature`, `"Find Creatures (Map)"` |
| 8 | `Find Pickupable Items` | *(none)* | `SEARCH_ON_MAP_PICKUPABLE` | `SearchCategory::Pickupable`, `"Find Pickupable (Map)"` |
| 9 | `Find Missing Grounds` | *(none)* | `SEARCH_ON_MAP_MISSING_GROUND` | `SearchCategory::MissingGround`, `"Find Missing Grounds (Map)"` |
| 10 | `Find Everything` | *(none)* | `SEARCH_ON_MAP_EVERYTHING` | `SearchCategory::Everything`, `"Find Everything (Map)"` |

#### B. `Selection` Menu (`Find Item on Selection` + `Find on Selection` Submenu — 10/10 Symmetry, enabled when `hasSession && hasSelection`, no default hotkeys)
| Menu Path | Action ID | Behavior / Query Title |
| --- | --- | --- |
| `Selection -> Find Item on Selection` | `SEARCH_ON_SELECTION_ITEM` | Opens `FindItemDialog("Search on Selection", only_pickupables=false, ActionSet::ConfirmOnly, DefaultAction::SelectItem, include_creatures=false)` -> item search with `SearchScope::Selection` (`"Search: <item_name>"`) |
| `Selection -> Find on Selection -> Find Everything` | `SEARCH_ON_SELECTION_EVERYTHING` | `Everything`, `"Find Everything (Selection)"` |
| `Selection -> Find on Selection -> Find Unique` | `SEARCH_ON_SELECTION_UNIQUE` | `UniqueId`, `"Find Unique ID (Selection)"` |
| `Selection -> Find on Selection -> Find Action` | `SEARCH_ON_SELECTION_ACTION` | `ActionId`, `"Find Action ID (Selection)"` |
| `Selection -> Find on Selection -> Find Container` | `SEARCH_ON_SELECTION_CONTAINER` | `Container`, `"Find Containers (Selection)"` |
| `Selection -> Find on Selection -> Find Writeable` | `SEARCH_ON_SELECTION_WRITEABLE` | `Writeable`, `"Find Writeables (Selection)"` |
| `Selection -> Find on Selection -> Find Teleports` | `SEARCH_ON_SELECTION_TELEPORT` | `Teleport`, `"Find Teleports (Selection)"` |
| `Selection -> Find on Selection -> Find Creatures` | `SEARCH_ON_SELECTION_CREATURE` | `Creature`, `"Find Creatures (Selection)"` |
| `Selection -> Find on Selection -> Find Pickupable Items` | `SEARCH_ON_SELECTION_PICKUPABLE` | `Pickupable`, `"Find Pickupable (Selection)"` |
| `Selection -> Find on Selection -> Find Missing Grounds` | `SEARCH_ON_SELECTION_MISSING_GROUND` | `MissingGround`, `"Find Missing Grounds (Selection)"` *(approved intentional addition for 10/10 parity)* |

#### C. Related Entry Points & Hotkey Cleanup
- `Navigate -> Jump to Item...` (`JUMP_TO_ITEM_BRUSH`, default hotkey **`Ctrl+J`**): opens `FindItemDialog("Jump to Item", only_pickupables=false, ActionSet::SearchAndSelect, DefaultAction::SelectItem, include_creatures=true)`. All actions (`Select Item`, `Search Map`, and `Search Filtered`) execute cleanly (fixing Redux's bug where `Search Filtered` was ignored from `Ctrl+J`).
- `Window -> Search Results` (`WIN_SEARCH_RESULTS`): opens/focuses the dockable `Search Results` panel; has **no default hotkey** (1:1 Redux).
- **Legacy removal & hotkey migration**: legacy `ADVANCED_SEARCH` (`Ctrl+Shift+F`), legacy `QUICK_SEARCH`, `AdvancedSearchDialog`, and `SearchResultsWidget` are completely removed. `FIND_ITEM` (`Ctrl+F`) is the single source of truth; `Ctrl+Shift+F` is released for future `Edit -> Replace Items...` (`REPLACE_ITEMS`). `HotkeyRegistry::migrateLegacyBindings()` migrates saved `QUICK_SEARCH` bindings to `FIND_ITEM` and strips legacy `ADVANCED_SEARCH = Ctrl+Shift+F` from persisted user hotkey files.
- **Reusable `ConfirmOnly` picker**: `FindItemDialog` supports `ActionSet::ConfirmOnly` (with `only_pickupables` and `include_creatures` flags) for `Selection -> Find Item on Selection` and future callers (`Remove Items`, `Container/Tile Properties -> Add Item`).

---

### 2. Map Traversal & All 10 Search Predicates

#### Traversal Contract
- **Map scope (`SearchScope::Map`)**: scans all populated chunks across all 16 floors (`z = 0..15`). Creature-only queries skip chunks where `chunk->getCreatureCount() == 0` in O(1).
- **Selection scope (`SearchScope::Selection`)**: snapshots the deduplicated tile positions from `SelectionService::getSelectedTiles()` (1:1 tile-level parity with Redux's `!tile->isSelected()` check).
- **Per-tile visit order**:
  1. If creature matching is active: check `tile->getCreature()` (ignore `tile->getSpawn()`).
  2. If item matching is active:
     - Check `tile->getGround()` (`parent_container_name` empty).
     - Check every item in `tile->getItems()` (`parent_container_name` empty).
     - **Container BFS recursion**: for any item whose resolved `ItemType::isContainer()` is `true` and that has contained items, enqueue it for breadth-first traversal (depth cap `64` as cycle/corruption guard) and evaluate all nested children with `parent_container_name` set to the immediate parent container's display name, pushing nested containers onto the BFS queue. Never deduplicate by `(pos, server_id)` across distinct item instances — two identical containers on the same tile must both be visited and searched.

#### Exact Per-Mode Predicates & Grouping
| Mode | Exact Predicate | Grouping & Edge-Case Rules |
| --- | --- | --- |
| **Find Item (single ID / `Search Filtered`)** | `item->getServerId() == target_id` or `target_id_set.contains(id)`; creature entries match creature name/brush | **Always matches**, including **empty containers with `uid == 0 && aid == 0`** and **unset teleports `(0, 0, 0)`**. Classifies `SearchResultKind` by priority: `Container > Teleport > UniqueId > ActionId > Writeable > GenericItem`. Traverses inside containers via BFS. `Search Filtered` collects **all** currently filtered item Server IDs and creature entries with **no arbitrary cap and no confirmation dialog** (exact Redux unbounded filtered search; title `"Filtered Search (N items)"`). |
| **Find Unique** | `item->getUniqueId() > 0` | Searches ground, tile stack, and nested container contents (BFS). Grouped by item Server ID. |
| **Find Action** | `item->getActionId() > 0` | Searches ground, tile stack, and nested container contents (BFS). Grouped by item Server ID. |
| **Find Container** | `type && type->isContainer()` **AND** `(!children.empty() \|\| uid > 0 \|\| aid > 0)` | 1. Empty containers with `uid == 0 && aid == 0` are **excluded** in categorical searches.<br>2. **`Depot` is NOT a container** (`ItemType::isContainer()` must be `false` for depots).<br>3. Nested qualifying containers emit their own `Container` result entry.<br>4. Immediate child summaries record display count as: `isStackable() ? inner->getCount() : ((inner_type->hasFlag(ClientCharges) \|\| inner_type->extra_chargeable) ? (inner->getCharges() > 0 ? inner->getCharges() : inner->getCount()) : 1)` (handling TME storing charges in `Item::getCharges()` separately from `Item::getCount()`). |
| **Find Writeable** | `!item->getText().empty()` | Tests **non-empty instance text** (`ATTR_TEXT`), NOT the definition flag `CanWriteText`. Searches ground, stack, and containers (BFS). |
| **Find Teleports** | `type && type->isTeleport()` **AND** `(dest && (dest->x != 0 \|\| dest->y != 0 \|\| dest->z != 0) \|\| uid > 0 \|\| aid > 0)` | Excludes unset `(0, 0, 0)` / null-destination teleports unless `uid > 0` or `aid > 0`. |
| **Find Creatures** | `tile->hasCreature()` | Matches both **Monsters** and **NPCs**. Ignores `tile->getSpawn()`. Subtitle format: `"{Monster\|NPC} | Spawn: {t}s | Dir: {dir}"`. Grouped by creature name (`group.id = lookType`). |
| **Find Pickupable Items** | `type && type->isPickupable()` | Searches ground, tile stack, and nested container contents (BFS). |
| **Find Everything** | Bitmask `UniqueId \| ActionId \| Container \| Writeable \| Teleport` | **Excludes `Creature`, `Pickupable`, and `MissingGround`.** Strict single-entry priority per item instance: **`Container > Teleport > UniqueId > ActionId > Writeable`** (max 1 result entry per item instance), while preserving all populated attributes (`uid`, `aid`, `text`, `teleport_destination`, `container_items`) on that entry so the card displays every token simultaneously. |
| **Find Missing Grounds** | `MissingGroundRules::evaluateMissingGroundWithReason(...) != None` | See §3 below. |

- **Default group ordering**: descending by `children.size()`, tie-breaking alphabetically by group name (case-insensitive ASCII).
- **Single-group auto-expand**: when a completed search produces exactly 1 group (`groups.size() == 1`), `groups[0].expanded` is automatically initialized to `true`.

---

### 3. `Find Missing Grounds` Contract (9 Roles, 6 Reasons, Upstream Void Probing)

Matches `E:\Github\REDUX-WX/source/map/missing_ground.h` and `missing_ground_tile.cpp` 1:1 (shared pure `constexpr` header `Domain/Search/MissingGroundRules.h` + service `Services/Search/MissingGroundClassifier`, ready for reuse by `Show -> Show Missing Ground`).

1. **9 Tile Role Flags (`MissingGroundRoleFlags`)**:
   - `HasGround`: tile has ground (`tile->hasGround()`).
   - `OpenFloor`: `HasGround`, walkable ground (not `Unpassable`, not `BlockPathfinder`, not `TrashHolder`), and tile does not have `HasWall` or `Barrier`.
   - `HasWall`: any item on tile is a wall (also sets `Barrier`).
   - `Barrier`: `HasWall` or any item with `BlockMissiles && Unpassable`.
   - `Functional`: tile has creature, spawn, house exit, town temple position (pre-indexed `Core::FlatHashSet<uint64_t>` from `ChunkedMap::getTowns()`), floor-change item, teleport, non-wall door, or (`isHouseTile || tile->hasFlag(TileFlag::ProtectionZone) || zoneStore->hasDataAt(pos)`) when tile has neither `HasWall` nor `IsTrim`.
   - `HasSoftContent`: any item is carpet, table, moveable, or pickupable.
   - `IsBottomClip`: flat bottom item (`always_on_top_order == 1` / `AlwaysOnBottom` top order 1) that is not a registered border, optional border, wall, or soft content.
   - `IsTrim`: `Unpassable` item without `Barrier`, `Functional`, or `HasSoftContent` (suppresses exterior ledges, cornice trims, balcony brackets).
   - `HasStaticContent`: remaining static non-flat-border item content.
   - **TME brush/item classification cache**: built once per scan as a flat `uint16_t`-indexed byte table (`~64 KiB`) encoding `{IsWall, IsCarpet, IsTable, IsBorder, IsOptionalBorder}` from `BrushRegistry::getRegisteredBrushesForItem()` (`BrushType::Wall`/`Carpet`/`Table`), `isRegisteredBorderItem()`, `isOptionalBorderItem()`, with fallback to `ItemType::isWall()`/`isBorder()`.
2. **6 Reasons (`MissingGroundReason`) in strict evaluation priority** (only when `!HasGround`, inspecting cardinal `N, E, S, W`, 2.5D occlusion diagonal `SE`, and corner diagonals `NW, NE, SW`):
   1. `Functional` (`"functional tile without ground"`): `Functional && (not_void_edge || open_floors >= 2)`.
   2. `MaskedByCarpetOrContent` (`"masked by carpet/content"`): unblocked surface (`!(HasWall | Barrier | IsTrim)`) with `(HasSoftContent && (not_void_edge || open_floors >= 2)) || (IsBottomClip && not_void_edge)`.
   3. `OccludedBehindBarrier` (`"occluded behind wall/mountain"`): `occluded_25d` (`E | S | SE` has `Barrier`), unblocked surface, and `(opposite_open_floors || open_floors >= 3 || (voids == 0 && open_floors >= 1))`.
   4. `InteriorWall` (`"interior wall without ground"`): `HasWall && (opposite_open_floors || open_floors >= 3)` (exterior wall seams with `open_floors == 1` are suppressed).
   5. `SealedPocket` (`"sealed pocket without ground"`): `HasWall` (`any_grounds >= 3 || (voids == 0 && (opposite_any_grounds || grounded_corner))`), `IsTrim` (`voids == 0 && open_floors >= 2`), or `HasStaticContent` (`voids == 0 && (opposite_any_grounds || any_grounds >= 3)`).
   6. `SurroundedInterior` (`"surrounded interior without ground"`): non-wall `Barrier` (`opposite_open_floors || open_floors >= 3 || any_grounds >= 3 || open_floor_opposite_grounded_wall`), `IsTrim` (`voids == 0 && open_floors >= 3`), or `HasStaticContent` (`open_floors >= 3`).
3. **Upstream void probing, bounds, deduplication, and grouping**:
   - In **`SearchScope::Map` ONLY** (explicitly skipped in `SearchScope::Selection`), every tile with `Barrier` probes the 3 upstream positions `(-1, 0)`, `(0, -1)`, `(-1, -1)`. If the probed coordinate has no allocated tile (`nullptr`), evaluate it with `self = None` so invisible 2.5D-occluded empty voids behind walls/mountains are caught.
   - Coordinates outside `[0, map_width) x [0, map_height)` (when map dimensions > 0) are clamped/ignored during both neighbor lookup and upstream probing.
   - Results are sorted by `(z, y, x)` and **deduplicated by `Position`** (multiple adjacent barriers can probe the same empty tile).
   - Representation & group assignment: top item (`items.back()`, grouped by Server ID) -> creature (grouped by creature name) -> spawn-only (synthetic group `"Spawns"`, badge) -> empty void tile (synthetic group `"Empty Tiles"`, badge).

---

### 4. All 37 `FindItemDialog` Filters (`15 OR + 22 AND`) & Metadata Resolution

Filter evaluation semantics:
`(any checked OR bit matches, or all pass when OR mask == 0) AND (all checked AND bits match) AND (text query matches)`.
Checking any `AND` bit excludes creature rows (creature rows carry `AND` masks == `0`).

#### A. `OR` Section — 15 Type Filters (2-column grid, disjunction)
| # | UI Label | Redux Predicate | TME Resolution & Wave 0 Contract |
| --- | --- | --- | --- |
| 1 | `Depot` | `def.isDepot()` | `item.isDepot()`. **Wave 0 fix**: guard `ItemDefinitionResolver::normalizeResolvedItemType()` with `if (item.item_type == ItemTypeEnum::None)` so OTB `group == Container` never overwrites XML `Depot`. |
| 2 | `Mailbox` | `def.isMailbox()` | `item.isMailbox()`. Protected by the same `item_type == None` guard. |
| 3 | `Trash Holder` | `def.isTrashHolder()` | `item.isTrashHolder()`. Protected by the same `item_type == None` guard. |
| 4 | `Container` | `def.isContainer()` | `item.isContainer()` (`item_type == ItemTypeEnum::Container`); excludes `Depot` once #1 is fixed. |
| 5 | `Door` | `def.isDoor()` | `item.isDoor()`. |
| 6 | `Magic Field` | `def.isMagicField()` | `item.isMagicField()`. |
| 7 | `Teleport` | `def.isTeleport()` | `item.isTeleport()`. |
| 8 | `Bed` | `def.isBed()` | `item.isBed()`. Protected by `item_type == None` guard. |
| 9 | `Key` | `def.isKey()` | `item.isKey()`. |
| 10 | `Podium` | `def.isPodium()` | `item.isPodium()`. **Wave 0 fix**: wire `CanonicalFlags::PODIUM` in `DatReaderBase` and `f.showOffSocket` in `ProtobufToDatConverter` via `DatItemFragment::is_podium`, propagated in `applyDatFragment()` when `item_type == None`. |
| 11 | `Weapon` | `weapon_type != NONE && != AMMO` | `item.isWeapon()` helper (`weapon_type != WeaponType::Ammo && (weapon_type != WeaponType::None \|\| group == ItemGroup::Weapon)`). **Wave 0 fix**: pass Protobuf `f.weaponType` through `DatItemFragment::weapon_type` into `applyDatFragment()`. |
| 12 | `Ammo` | `weapon_type == AMMO` | `item.isAmmo()` helper (`weapon_type == WeaponType::Ammo \|\| group == ItemGroup::Ammunition` — exact Redux + OTB/Protobuf parity; keeps bows/crossbows with `ammoType` as `Weapon` and torches/trinkets with `slotType="ammo"` as `Armor`). **Wave 0 fix**: pass Protobuf `f.ammo` via `DatItemFragment::is_ammo`. |
| 13 | `Armor` | `(slot_position & (HEAD\|NECK\|ARMOR\|LEGS\|FEET\|RING)) \|\| ((slot & AMMO) && weapon != AMMO)` | Unified `item.isArmor()` helper (`hasSlotPosition(Head\|Necklace\|Armor\|Legs\|Feet\|Ring) \|\| (hasSlotPosition(Ammo) && weapon_type != WeaponType::Ammo) \|\| group == ItemGroup::Armor \|\| armor > 0`). |
| 14 | `Rune` | `def.group() == ITEM_GROUP_RUNE` | **Wave 0 fix**: add `ItemTypeEnum::Rune` + `ItemType::isRune()`, parse `"rune"` in `ItemXmlReader` and `SrvReader`. |
| 15 | `Creature` | `row.kind == Creature` | `ClientDataService::getCreatures()` indexed by value in `ItemCatalogService` (disabled & unchecked when `include_creatures == false`). |

#### B. `AND` Section — 22 Filters (7 Property + 7 Interaction + 8 Visual, 2-column grid, conjunction)
| # | UI Label | Subgroup | Redux Predicate | TME Mapping & Wave 0 Contract |
| --- | --- | --- | --- | --- |
| 1 | `Unpassable` | Property | `ItemFlag::Unpassable` | `item.isBlocking()` |
| 2 | `Unmovable` | Property | `!ItemFlag::Moveable` | `!item.isMoveable()` (fixes legacy inversion) |
| 3 | `Block Missiles` | Property | `ItemFlag::BlockMissiles` | `item.blocksProjectile()` |
| 4 | `Block Pathfinder` | Property | `ItemFlag::BlockPathfinder` | `item.hasFlag(ItemFlag::BlockPathfinder)` |
| 5 | `Has Elevation` | Property | `ItemFlag::HasElevation` | `item.hasFlag(ItemFlag::HasElevation) \|\| item.elevation > 0` (avoids AND-requiring both for OTB-only items) |
| 6 | `Floor Change` | Property | `def.isFloorChange()` | `item.floor_change \|\| item.hasFlag(ItemFlag::FloorChange)` |
| 7 | `Full Tile` | Property | `ItemFlag::FullTile` | `item.hasFlag(ItemFlag::FullTile)` |
| 8 | `Readable` | Interaction | `ItemFlag::CanReadText` | `item.isReadable()` |
| 9 | `Writeable` | Interaction | `ItemFlag::CanWriteText` | `item.isWriteable()` (`group == Writeable \|\| CanWriteText`) |
| 10 | `Pickupable` | Interaction | `ItemFlag::Pickupable` | `item.isPickupable()` (locked checked & disabled when `only_pickupables == true`) |
| 11 | `Force Use` | Interaction | `ForceUse \|\| MultiUse` | `item.hasFlag(ItemFlag::ForceUse) \|\| item.hasFlag(ItemFlag::Useable)` |
| 12 | `Dist Read` | Interaction | `ItemFlag::AllowDistRead` | `item.allowDistRead()` |
| 13 | `Rotatable` | Interaction | `ItemFlag::Rotatable` | `item.hasFlag(ItemFlag::Rotatable)` (does not require `rotateTo != 0` so DAT/Protobuf-only items match) |
| 14 | `Hangable` | Interaction | `ItemFlag::IsHangable` | `item.isHangable()` |
| 15 | `Has Light` | Visual | `sprite && sprite->hasLight()` | `item.light_level > 0 \|\| item.light_color > 0` |
| 16 | `Animation` | Visual | `isAnimated() \|\| frames > 1` | `item.hasFlag(ItemFlag::Animation) \|\| item.animate_always \|\| item.has_animation_data \|\| item.frames > 1` |
| 17 | `Always Top` | Visual | `AlwaysOnTopOrder > 0` | `item.always_on_top_order > 0` |
| 18 | `Ignore Look` | Visual | `ItemFlag::IgnoreLook` | `item.hasFlag(ItemFlag::IgnoreLook)` |
| 19 | `Has Charges` | Visual | `Charges > 0 \|\| ClientChargeable \|\| ExtraChargeable` | `item.charges > 0 \|\| item.hasFlag(ItemFlag::ClientCharges) \|\| item.extra_chargeable` |
| 20 | `Client Charges` | Visual | `ItemFlag::ClientChargeable` | `item.hasFlag(ItemFlag::ClientCharges)`. **Wave 0 fix**: remove `dat.has_default_action \|\| dat.default_action > 0` from setting `ClientCharges` in `ItemDefinitionResolver`, and decouple XML `charges > 0` so it sets `item.charges` only (never `ItemFlag::ClientCharges`). |
| 21 | `Decays` | Visual | `ItemFlag::Decays` | `item.decays()`. **Wave 0 fix**: wire Protobuf `expire`/`expirestop`/`wearout`/`clockexpire` via `DatItemFragment::decays`, respecting `CanNotDecay`. |
| 22 | `Has Speed` | Visual | `WaySpeed != 100` | `item.speed > 0` (TME default speed is `0`, vs Redux default `100`, so `speed > 0` captures all speed-bearing items including `100`). |

---

### 5. Dual-Mode `FindItemDialog` Contract

- **Modes (`FindItemActionSet`)**:
  - `SearchAndSelect` (`Ctrl+F`, `Ctrl+J`): Pattern A right-aligned footer cluster with equal-width buttons **`[Search Filtered] [Search Map] [Select Item] [Cancel]`** (`Cancel` strictly rightmost, neutral/subtle; primary accent on the mode's default CTA — `Search Map` for `Ctrl+F`, `Select Item` for `Ctrl+J`). Persists state (query text, `OR`/`AND` masks, selected key, window geometry, `List`/`Grid` mode, tile size, grid spacing, dog-ear, labels) under `[search_finder]` in `config.toml` (`Services::AppSettings::SearchFinderSettings`), plus shares global `paletteShowDecayMarkers`.
  - `ConfirmOnly` (`Selection -> Find Item on Selection`, pickers): Pattern A footer **`[OK] [Cancel]`** (`OK` primary accent, `Cancel` rightmost), `include_creatures = false`, does not overwrite persisted `[search_finder]` state.
- **Left Filter Pane (scrollable, `minWidth ~360 px`)**:
  - `Search` input with placeholder `"Name, SID, or CID..."` + square `[X]` clear button resetting both query text and all unlocked filter checkboxes.
  - `OR` (15 checkboxes, 2 columns) and `AND` (22 checkboxes, 2 columns), honoring `only_pickupables` (forces `Pickupable` checked & disabled) and `include_creatures` (forces `Creature` unchecked & disabled).
  - Compact `Hints` block noting LMB double-click (`Search Map` / `Confirm`) and RMB double-click (`Select Item`).
- **Query Tokenizer, Wildcards & Ranking (`ItemCatalogService`)**:
  - Whitespace-separated tokens combined with **AND**; each token strips outer non-alphanumeric punctuation (preserving leading/trailing `*`) and supports `*sub*`, `pre*`, `*suf`.
  - Exact full lowercase label match scores `0`.
  - **Text token** scoring against each row's search terms (`name` tokens + `SID` + `CID`): exact `0`; without wildcards or `pre*` prefix match `10 + (term.size() - token.size())`; `*suf` suffix `20 + diff`; `*sub*` contains `30 + diff`.
  - **Pure numeric token**: without wildcards requires **exact** match (`0`; e.g., `2160` does NOT match `21600`, while `2160*` matches prefix `10 + diff`; `"2handed"` is a text token, never `std::stoi`-parsed as `2`).
  - Total score adds `row.search_terms.size()`.
  - Ordering: empty query -> `(client_id [creatures last], server_id, lower_label)`; non-empty query -> `(score, token_count, lower_label, server_id, client_id)`. Explicit sort popups (`By ID`, `By Name`, `Default` x `Asc`/`Desc`) apply on top.
- **7-Button Square Icon-Only Toolbar (`UI/Utils/ToolbarButtons.h`, `ImVec2(frame_h, frame_h)`, tooltips with `ImGuiHoveredFlags_AllowWhenDisabled`)**:
  1. `Sort ascending (A-Z)` (`By ID`, `By Name`, `Default`)
  2. `Sort descending (Z-A)` (`By ID`, `By Name`, `Default`)
  3. `Toggle labels` (Grid mode)
  4. `Tile size` (`32x32`, `48x48`, `64x64`, `96x96`, `128x128`, `List`)
  5. `Brush indicator` (dog-ear corner triangle)
  6. `Decay markers` (global `paletteShowDecayMarkers`)
  7. `Grid spacing` (`Compact 2px`, `Normal 4px`, `Relaxed 6px`)
- **`List` & `Grid` Views (`FindItemResultsView`)**:
  - `List`: virtualized via `ImGuiListClipper`, columns `Image (56px) | SID (110px) | CID (110px) | Name`; creature rows consistently display `"-"` for both `SID` and `CID`.
  - `Grid`: justified grid via `computeJustifiedGridColumns` + `ImGuiListClipper` + `PaletteSlotRenderer`, floating hover pill `"SID: <sid>   CID: <cid>   <label>"` (`"SID: -   CID: -   <name>"` for creatures), rich `PaletteTooltipCard` on hover, respects `AppSettings::uiAnimationMode` (`Off`/`OnHover`/`Always`), `TileIndicatorPainter` for technical items, and `?` fallback for missing sprites.
  - Keyboard: `Up/Down/Left/Right/PgUp/PgDn/Home/End` navigate results even while focus is in the search box; `Enter` triggers default CTA; `Esc` closes the dialog **only when the dialog window is focused**.
  - **Double-LMB**: triggers `Search Map` (or `Confirm` in `ConfirmOnly`).
  - **`Select Item` & Double-RMB (Approved Decision #4)**: exact Redux behavior — closes the dialog, resolves and activates `RawBrush` (via `BrushRegistry::getOrCreateRAWBrush`) or `CreatureBrush` through `ICanvasModeService::activateBrush()`, and calls `PaletteWindowManager::jumpToBrush("", "", brush)` (focusing the brush with the 2 s green pulse, falling back to `All items` / `All brushes`). To replace Redux's 300 ms `deferred_select_timer_` cleanly in ImGui, an **RMB-release guard** holds dismissal until `!ImGui::IsMouseDown(ImGuiMouseButton_Right)` and suppresses map-canvas RMB for 1 frame so `MapContextMenu` never opens on release.

---

### 6. Dockable `SearchResultsPanel` Contract

- **2-Row Compact Toolbar**:
  - Row 1 (uniform square icon-only buttons with `AllowWhenDisabled` tooltips): `Sort ascending (A-Z)` (`By ID`/`By Name`/`Default`), `Sort descending (Z-A)`, `Expand all`, `Collapse all`, `Refresh` (highlighted with `SemanticColors::WARNING` when `session.getMapMutationEpoch() != state.snapshot_mutation_epoch`), and `Find Item...` shortcut button.
  - Row 2: live filter input `"Search..."` with `[X]` clear button (`Esc` clears filter when focused).
  - Active-scan banner (visible only while a `MapSearchJob` is running for the active session): smooth progress bar (`processed / total`) + `Cancel` button.
- **Live Filtering & Auto-Expand (`SearchResultProjector`)**:
  - Case-insensitive substring matching across: group name, group ID, child `UID`, `AID`, `item_id`, tile coordinates (`x`, `y`, `z`, and `"position:"`), `text`, `subtitle`, teleport destination `dx,dy,dz`, parent container name, and **every contained item's `item_id` and resolved name inside `container_items`** (via `ItemDefinitionStore`).
  - Auto-expand rules when filter is non-empty: groups matching by header expand iff `children.size() <= 100`; groups matching via children always expand.
- **Virtualized Variable-Height Cards (`SearchResultCardRenderer` & `SearchSlotBadges`)**:
  - Exact Redux heights (`search_card_metrics.h`): **`GroupHeader = 38 px`**, **`NormalChild = 44 px`** (`20 px` indent), **`ContainerChild = 74 px`** (`20 px` indent), `card_spacing = 4 px`, `grid_padding = 4 px`.
  - Virtualization uses precomputed cumulative `y` offsets in `SearchResultProjector` + `std::lower_bound` over `[scroll_y, scroll_y + view_h]` + top/bottom `ImGui::Dummy` spacers (`O(log N + visible)` — no `ImGuiListClipper` uniform-height distortion).
  - **GroupHeader (`38 px`)**: ASCII-safe chevron (`ICON_FA_CARET_RIGHT` / `ICON_FA_CARET_DOWN` or filled triangle — never Unicode `▸`/`▾`), `#index`, `32x32` sprite (or `MissingGround` badge), group name, right-aligned `(N match|matches)`.
  - **NormalChild (`44 px`)**: `#index`, sunken `32x32` sprite, 2 lines:
    - Line 1: theme-aware `SemanticColors` tokens — `Dest: [x, y, z]`, `subtitle` (Creature / MissingGround), `Pickupable`, `UID: <n>`, `AID: <n>`, `Inside <container>` (when nested inside a container), `Text: "..."` (fallback: `"Container Instance"` / `"Item Instance"`).
    - Line 2: `Position: [x, y, z]`.
  - **ContainerChild (`74 px`)**: left `#index` + vertically centered `32x32` container sprite; right side:
    - Row 1 — **Inline contents strip** (`computeContainerStripLayout`, `32x32` sunken slots, `36 px` step): renders direct container children; empty containers (e.g., with `UID`/`AID`) draw one empty sunken slot + `(empty)`; items with `count > 1` draw a `Typography::Role::Small` count badge bottom-right with `(+1, +1)` drop shadow; overflow renders a terminal `+N` slot; each slot highlights on hover with its own tooltip (`"Nx Name"` / `"Name"`).
    - Row 2 — attribute tokens above `Position: [x, y, z]`.
- **Navigation, Keyboard & Context Menu (Approved Decision #5)**:
  - **Left-click (single or double) on a result**: switches active floor to `pos.z` and centers the viewport via `MapViewCamera::centerOnTile(pos)` with exact upper-floor parallax (`Core::FloorIterator::getFloorOffset(pos.z, pos.z)` for `z < 7`, centered `+0.5f`), **without modifying map selection** (1:1 Redux). Provides an extension hook for future `GOTO_PREVIOUS_POSITION` (`P`).
  - **Keyboard navigation**: `Up` / `Down` move selection across visible rows (auto-scrolling into view); `Right` expands a collapsed group; `Left` collapses an expanded group or moves from a child to its parent group header; `Enter` toggles a group header or jumps to the selected match.
  - **RMB context menu on a result**:
    1. `Jump to Position`
    2. `Select Tile on Map` (via `SelectionService::BatchScope`)
    3. `Copy Position` (copies `x, y, z` to clipboard)
    4. `Open Properties...` (live lookup by `(position, entity_instance_id)` — shows a non-fatal stale-result notification if the item/creature was deleted or moved)
    5. `Select Brush in Palette` (`RawBrush` / `CreatureBrush` + `PaletteWindowManager::jumpToBrush`)
- **Status Bar**:
  - Unfiltered: `"{query_title}: {total_groups} groups | {total_matches} matches"` (1:1 Redux).
  - Filtered: shows both filtered and total counts (`"{query_title}: {filtered_groups}/{total_groups} groups | {filtered_matches}/{total_matches} matches"`).

---

### 7. ImGui Architectural Contracts & Safety Invariants

- **Strict Layer Boundaries (`tools/check_arch.py`, zero exceptions)**:
  - `Domain/Search` depends on zero outer layers.
  - `Services/Search` depends only on `Domain`, `Core`, `Utils`, `Services`, and read-only `Brushes/BrushRegistry` (never `UI`, `Rendering`, `Presentation`, `Controllers`, `Application`).
  - `UI/Widgets/Search`, `UI/Dialogs/Search`, and `UI/Panels/SearchResultsPanel` emit typed result/action structs (`FindItemDialogResult`, `SearchPanelAction`) and never include `Application/`, `Presentation/`, or `Controllers/`.
  - `Controllers/SearchController` uses `using SessionID = uint32_t;` + an injected `SessionResolver` callback (no `RenderingManager.h`, no `MapTabManager` coupling, no Controller->Controller includes, headless-testable).
  - Every `.cpp`/`.h` stays `<= 750` lines (decomposed by responsibility, never split into `FooOps2.cpp`).
- **Non-Blocking Time-Sliced Execution with Synchronous Fork-Join Workers**:
  - Every map and selection scan runs through `MapSearchScanner::step(...)` drained once per frame in `Application::update()` -> `SearchController::processFrame()` with adaptive budgets (`kFirstFrameBudget = 28 ms`, `kContinuationBudget = 12 ms`). Inside `step()`, a synchronous fork-join `ChunkWorkerPool` reads chunks concurrently and joins all worker threads before `step()` returns (zero asynchronous background reads outside `step()`, zero data races with main-thread map edits, smooth UI, instant `Cancel`).
- **Per-Tab Isolation & Zero-UAF Lifecycle**:
  - `EditorSession` owns `Domain::Search::SearchSessionState search_state_` by value.
  - **Tab switch (`CallbackMediator::on_tab_changed_`)**: rebinds `SearchResultsPanel` to the newly active session's `search_state_` without canceling or clobbering another tab's state.
  - **Tab close (`SessionLifecycleManager::setSessionDestroyCallback`)**: invokes `SearchController::onSessionDestroyed(session_id)` *before* `EditorSession`/`ChunkedMap` destruction to drop any active `MapSearchJob`.
  - **All maps closed / client change / Startup (`WorkspaceController::unbindSession()`)**: invokes `SearchController::onClientDataUnloaded()` (cancels all jobs, invalidates `ItemCatalogService`) and immediately closes `DialogContainer::find_item`.
  - **Editor-only render gate (`RenderOrchestrator`)**: `SearchResultsPanel` renders only inside `renderEditorState()`; `dialogs.find_item` renders only when `state == Editor && active_session && client_data`.
  - **Zero raw pointers across frames**: `ItemCatalogService` stores value-only catalog rows keyed on `(ClientDataService*, ClientDataService::getCatalogEpoch(), include_creatures)` (epoch increments on `load`, `loadProtobuf`, `loadItemData`, `loadCreatureData`, `addMissingCreatureType`, and `clear`). `SearchResultEntry` stores `uint64_t entity_instance_id` rather than `Item*`/`Creature*`.
- **Render Loop, Typography, Themes & CTA Rules**:
  - Zero per-frame heap allocations in visible card rendering (`std::array<char, N>` + `std::format_to_n`), sprites resolved on-demand via `UiSpriteFactory` LRU.
  - Single font family **Verdana** via `Typography::ScopedFont` (`Small`/`Body`/`Title`) — zero `ImGui::SetWindowFontScale(...)`.
  - Strictly ASCII-safe UI strings (`-`, `|`, `...`, `ICON_FA_*`), full 16 Dark/Light theme support via `SemanticColors` & `resolvePaletteSlotColors()`, and Pattern A CTA ordering with uniform cluster widths.

---

## Edge Cases
- [x] Empty tile / missing ground (including 2.5D-occluded `nullptr` upstream void tiles probed via `(-1, 0)`, `(0, -1)`, `(-1, -1)` in `Map` scope, and skipping upstream void probing in `Selection` scope)
- [x] Map boundaries / negative coords (`x < 0`, `y < 0`, `x >= map_width`, `y >= map_height` clamped/ignored in `MissingGroundClassifier`; large coordinates `x >= 4096` never truncated modulo 4096)
- [x] Upper floors / parallax (`z < 7`: `MapViewCamera::centerOnTile(pos)` applies `Core::FloorIterator::getFloorOffset(pos.z, pos.z)` so `z = 0` centers identically to `z = 7`)
- [x] Container recursion & edge cases (nested BFS up to depth 64; two identical containers on the same tile both searched; empty containers skipped in `Find Container` / `Find Everything` unless `uid > 0 || aid > 0`, but matched in `Find Item`; `Depot` excluded from `Find Container`; stackable count vs `Item::getCharges()` badge parity; `+N` strip overflow & `(empty)` slot)
- [x] Teleport `(0, 0, 0)` / null destination (skipped in `Find Teleports` / `Find Everything` unless `uid > 0 || aid > 0`, but matched in `Find Item`)
- [x] Item metadata edge cases (`Depot`/`Mailbox`/`TrashHolder`/`Bed`/`Rune` preserved over OTB `Container`; `ClientCharges` independent of `default_action` and XML `charges`; `Unmovable` = `!isMoveable()`; `"2handed"` tokenized as text, not numeric ID `2`; exact numeric SID/CID match without wildcards; creature rows display `"-"` for SID/CID and are excluded when any `AND` filter is checked)
- [x] Multi-tab, mid-scan & client-reload safety (switching tabs, closing a background tab mid-scan, deleting chunks mid-scan, returning to Startup, importing monsters updating `catalog_epoch_`, and stale-result detection via `getMapMutationEpoch()` + `Open Properties` on deleted items)
- [x] RMB double-click `Select Item` release guard (never opens `MapContextMenu` on the map canvas after dismissing `FindItemDialog`)

---

## Intentional Divergences & Improvements Over REDUX-WX

1. **10/10 Selection Symmetry (`SEARCH_ON_SELECTION_MISSING_GROUND`)** *(Approved Decision #1)*: Adds `Find Missing Grounds` to `Selection -> Find on Selection` in `data/menubar.toml` so all 10 `Search` modes have matching selection-scoped counterparts (upstream void probing remains disabled in `Selection` scope, matching Redux's `FindMissingGrounds(map, true)`).
2. **Non-Blocking Adaptive Time-Sliced Scanning with Synchronous Fork-Join Workers** *(Approved Decision #3)*: Unlike Redux's blocking `fut.get()` on the UI thread, all searches (including unbounded `Search Filtered` with no arbitrary cap or confirmation dialog) execute incrementally via `SearchController`'s adaptive `28 ms` first-frame / `12 ms` continuation frame budgets and a synchronous fork-join `ChunkWorkerPool` (all worker threads join before `step()` returns) with a live progress bar and instant `Cancel`.
3. **Clean Hotkey Contract & `Ctrl+J` Bug Fix** *(Approved Decision #2)*: Legacy `ADVANCED_SEARCH` (`Ctrl+Shift+F`) is removed, `FIND_ITEM` (`Ctrl+F`) is the single entry point, `WIN_SEARCH_RESULTS` has no default hotkey (1:1 Redux), and `Ctrl+J` (`JUMP_TO_ITEM_BRUSH`) honors `Search Filtered` in addition to `Select Item` / `Search Map` (fixing Redux's ignored-filtered-search bug).
4. **ImGui RMB-Release Guard for `Select Item`** *(Approved Decision #4)*: Preserves exact Redux `Select Item` / double-RMB behavior (close dialog + activate `RawBrush`/`CreatureBrush` + `PaletteWindowManager::jumpToBrush`), replacing Redux's 300 ms timer with deterministic `!IsMouseDown(Right)` + 1-frame canvas RMB suppression.
5. **Keyboard Navigation & RMB Context Menu in `Search Results`** *(Approved Decision #5)*: Adds `Up/Down/Left/Right/Enter` navigation and an RMB context menu (`Jump to Position`, `Select Tile on Map`, `Copy Position`, `Open Properties...`, `Select Brush in Palette`) while keeping left-click strictly camera+floor navigation without altering map selection.
6. **Per-Tab Result Isolation & Staleness-Aware `Refresh`**: Each `EditorSession` owns its own `SearchSessionState` and `snapshot_mutation_epoch`, preventing cross-tab interference and lighting up a working `Refresh` button whenever the map is edited.
7. **Visibility Polish (`Inside <container>` Token & `filtered/total` Status)**: Renders nested container provenance (`Inside <container>`) directly on result cards and displays `filtered/total` counts in the status bar whenever the live filter is active.

---

## Completed Search & Overlay Enhancements (Wave A + Wave B + Refinement)

1. **`Show -> Show Missing Ground` Overlay (`Presentation/Overlays/MissingGroundOverlay.{h,cpp}`)**:
   - Bound to `ViewSettings::show_missing_ground` (default `false`, persisted `"view.show_missing_ground"`, forced `false` in `IngamePreviewRenderer::makeCleanPreviewSettings()`).
   - Two-tier zero-alloc cache: persistent `MissingGroundClassifier` with 34x34 halo role grids + per-chunk 1024-bit mask cache (`evaluateChunkMask`) validated against 3x3 neighbor chunk content versions and zone-store revisions, catching cross-chunk `OccludedBehindBarrier` `nullptr` voids and drawing Redux's `#FFCC00` two-line `"no"` / `"ground"` tile indicator (`UI::drawMissingGroundTileIndicator`).
2. **Smart Silhouette Pulse & Incremental Live-Tracking (`SearchTargetSilhouetteBuilder`, `SilhouetteImGuiBridge`, `SearchTargetPulseOverlay`, `SearchResultLiveTracker`)**:
   - Replaced bulk map/minimap search pins with a focused, zero-clutter single-target highlight stored in `Domain::Search::SearchSessionState::canvasPulse()` and exposed via `Core::ISessionUiState`.
   - Armed on `JumpToEntryAction` (left-click, double-click, `Enter`, or `"Jump to Position"` when target is live; stale/removed entries show a warning toast instead). Animates `2.0 s` active pulse -> `0.5 s` cosine ease-out -> calm steady golden silhouette contour while `Search Results` stays open; stays attached across normal map drags/edits and dismisses on panel close, `Esc` (panel or canvas), entity removal, `JumpToPositionAction`, Search-triggered tile selection (`SelectTileAction` / `SelectMultipleTilesAction`), `clearResults()`, `applyResults()`, and client unload.
   - `Domain::Tile` / `TileSnapshot` preserve map-assigned `entity_instance_id`s across moves and Undo/Redo while `EntityInstanceToken` copy-zeroing and `Tile::needsEntityStamp()` preserve full ABA safety for copies, clones, pastes, detached-tile moves, and delete-then-recreate.
   - `Services::Search::SearchResultLiveTracker` incrementally reconciles mutated tiles in `O(mutated_tiles)` (plus `reconcileTrackedEntries()` for bulk cleanups), updating moved positions (including nested containers and creatures), live attributes, `[Removed]` state + `"removed"` filter, Undo resurrection, tile-anchored `MissingGround` status, and active canvas pulse position without rescanning the map or resetting scroll.
   - `AppLogic::SearchTargetSilhouetteBuilder` resolves top-level items, nested container items (BFS up to depth 64 -> outer top-level container), and creature outfits via `TilePartCollector` / `SpriteGeometry` / `UnifiedSilhouetteMask`, pre-decodes target sprites via `SpriteManager::ensureAlphaMaskLoaded`, falls back to X-ray hatch when buried, returns `Resolution::None` for stale/missing non-zero IDs, and uses a sharp (`rounding = 0.0f`) `FallbackTileOutline` only for empty/Spawn-only `MissingGround` tiles or live 0-opaque-pixel technical items.
   - `Presentation::SearchTargetPulseOverlay` owns its own dedicated `SilhouetteOverlayRenderer`, `SilhouetteMaskUploadTracker`, `SilhouetteCbPayload`, and `SearchTargetSilhouetteCache` (zero collision with `SelectionOverlay`) and animates at 60 FPS via uniform updates.
   - Map right-click context menu (`UI/Map/MapContextMenu*`, `Presentation/MainWindow.h`, `Application/SearchMediator.cpp`) exposes **`Find Item on Map`** and **`Find Creature on Map`** to launch single-item/creature map searches directly from any tile.
3. **Multi-Selection & Context Menus (`SearchSelectionOps`, `SearchResultsPanel`, `SearchResultsContextMenus`)**:
   - Supports full explorer/IDE multi-select over visible projected child rows: plain click (select + jump + pulse), `Ctrl+Click` (toggle without jump), `Shift+Click` (contiguous range across group headers preserving anchor, without jump), `Ctrl+Shift+Click` (additive range union), `Ctrl+A` (select all visible child rows when panel focused and filter input inactive), `Shift+Up/Down`, `Esc` collapse, status bar `| N selected`, and RMB preservation when clicking inside a multi-selection.
   - Multi-selection RMB context menu offers `Select N Tile(s) on Map`, `Copy N Position(s)`, and `Clear Item Properties (M item(s))...`; group-header RMB menu offers group-scoped Select/Copy/Clear; child RMB menu includes `Jump to Teleport Destination` (`JumpToPositionAction`). Removed the redundant toolbar batch-actions and search-overlay toggle buttons.
4. **Destructive Confirmation Modal & Atomic `Clear Item Properties` (`ItemPropertyClearService`, `SearchClearConfirmController`)**:
   - `Services::Map::inspectClearableItemProperties()` performs a read-only top-down pre-inspection (matching `clearBatchItemProperties()` 1:1 on deduplicated and nested parent+child targets) so clean or stale targets emit an immediate info/warning toast instead of opening an empty modal.
   - Clearable targets always open a Pattern A destructive `UI::ConfirmationDialog` (`DialogContainer::search_clear_confirm` + `Presentation::SearchClearConfirmController`, bound to `SessionID` and cancelled on tab switch, session destroy, or client unload) displaying exact item/tile counts, cleared fields (`Action ID`, `Unique ID`, `Text / Description`, and `Container Contents` with non-empty container count), preserved fields, and `Ctrl+Z` undoability.
   - Confirmed single-item, multi-selection, and group clears execute atomically through `HistoryManager` (`ActionType::Properties`), notify `EditorSession::notifyTilesMutated()`, and skip clean/missing items with zero bogus undo entries.
5. **Performance & Visual Contrast Upgrades**:
   - Synchronous fork-join `ChunkWorkerPool` in `MapSearchScanner` (main thread + workers joining before `step()` returns, deterministic ascending worker merge, adaptive `28 ms` first-frame / `12 ms` continuation budgets in `SearchController` with scanner reuse), flat `uint8_t` item scan/role lookup tables, 34x34 chunk halo grid in `MissingGroundClassifier`, flat contiguous token arena + unified items/creatures cache in `ItemCatalogService`, compiled live filter fast-paths in `SearchResultProjector`, WCAG >= 5.0:1 Dark/Light token colors in `SearchSlotBadges`, and DPI-safe footer sizing in `SearchResultsPanel`.

---

## Verification
- **Headless test targets**:
  - `SearchServiceTests` (`ImguiMapEditor/Tests/SearchServiceTests.cpp` + `SearchTestFixtures.h`, `LABELS core services search`):
    - All 10 search modes in both `Map` and `Selection` scopes (including `MissingGround` 9 roles, 6 reasons, upstream void probing `(-1,0)/(0,-1)/(-1,-1)` onto `nullptr` tiles in `Map` vs skipped in `Selection`, map-boundary clamping, exterior trim/cornice, registered border, and exterior-wall seam false-positive suppression, `(z, y, x)` deduplication, and item/creature/`"Spawns"`/`"Empty Tiles"` grouping).
    - Container BFS (nested depth with `parent_container_name`, two identical containers on one tile, large coordinate `x = 12345 > 4095`, empty container vs `Depot` exclusion, stackable `getCount()` vs `getCharges()` vs normal `1` summaries).
    - Teleport `(0, 0, 0)` with/without `UID`/`AID`, `Everything` exact bitmask & strict single-entry priority (`Container > Teleport > UniqueId > ActionId > Writeable`) preserving all attributes, single-group auto-expand, and multi-group count-desc / case-insensitive ASCII tie-break ordering.
    - `ItemCatalogService`: all 15 `OR` + key `AND` filters (including `Unmovable` non-inverted, `HasElevation`, `Rotatable`, `ForceUse`, `HasCharges` vs `ClientCharges`, `Decays`, `HasSpeed`), creature exclusion under `AND` / `include_creatures = false`, `Deprecated`/`Changes` exclusion, exact numeric SID/CID vs wildcard scoring & ranking, `"2handed"` regression, unbounded `extractSearchTargets` / `buildFilteredSearchQuery`, and `ClientDataService::getCatalogEpoch()` auto-refresh.
    - `SearchResultProjector` & `computeContainerStripLayout`: `Default`/`ById`/`ByName` case-insensitive sorting, live filter matching title/UID/AID/`"position:"` and contained items (server ID & resolved name via `ItemDefinitionStore*`), auto-expand (`<= 100` headers / `> 100` collapsed / always children / manual state restoration), `filtered/total` metrics, variable `38/44/74 px` row offsets + `O(log N)` `findFirstVisibleRow`/`findRowAtY`, and `computeContainerStripLayout` (`empty`, fit-all, `+N` overflow).
    - Multi-frame `MapSearchScanner::step(0us)` parity, cancellation, mid-scan chunk removal, `SearchController` multi-session lifecycle via headless `SessionResolver` (tab isolation, `onSessionDestroyed`, `onClientDataUnloaded`, `refreshCurrentSearch` & staleness), and `HotkeyRegistry` defaults + legacy `QUICK_SEARCH`/`ADVANCED_SEARCH` migration.
  - `SearchEnhancementsTests` (`ImguiMapEditor/Tests/SearchEnhancementsTests.cpp`, `LABELS core services search`, zero GL context): covers parallel fork-join determinism (`step(50ms)` vs `step(0us)` on >= 24 chunks), `MissingGroundClassifier::evaluateChunkMask` & cross-chunk upstream voids, `ItemPropertyClearService` + full `HistoryManager` undo/redo (single item, nested container, batch parent+child+multi-tile atomic undo/redo, no-op & stale ID guards), `ItemCatalogService` flat token arena & `include_creatures` toggle cache parity, and `ViewSettings` defaults.
  - `SearchInteractionTests` (`ImguiMapEditor/Tests/SearchInteractionTests.cpp` + `SearchLiveTrackingTests.h`, `LABELS core services search`, zero GL context): covers `SearchSelectionOps` (`Ctrl`/`Shift`/`Ctrl+Shift`/`Ctrl+A`/`RMB` multi-select, collapsed-group scoping, deduplicated positions & clearable targets), `inspectClearableItemProperties` (AID/UID/Text/Desc/containers/nested/clean/stale 1:1 parity + custom undo labels), `SearchClearConfirmController` (ASCII-safe warning copy, `OpenedDialog`/`NothingClearable`/`TargetsMissing`/`InvalidContext`/`cancel`/`cancelIfSession`), `SearchCanvasPulseTarget` lifecycle (arm/epoch/dismiss/re-arm/clear), `SearchTargetSilhouetteBuilder` (top-level cold-jump item, nested container -> outer container, creature outfit, buried item X-ray fallback, `Resolution::None` for stale/missing non-zero IDs, `FallbackTileOutline` for Spawn-only/empty/live-invisible targets, and `updateCached` steady-state reuse + invalidation), and the 5 `SearchLiveTrackingTests.h` suites (move/nested-container/creature/undo/redo live tracking, tile-anchored `MissingGround` live tracking incl. spawn deletion, copy/paste/clone/detached-tile/delete-recreate ABA safety + `reconcileTrackedEntries`, smart pulse curve + headless ImGui `rounding = 0` triangle geometry regression guard, and map context menu `Find Item/Creature on Map`).
- **Existing regression test targets**: `ItemDatabaseResolverTest` (Wave 0 metadata/resolver fixes), `ProtobufAssetsTests`, `DatReaderTests`, `MenuBarTomlTests`, plus full `-AllTests -Test`.
- **Architecture & build gate**: `python -B tools/check_arch.py`, `.\tools\build.ps1 SearchServiceTests -Test`, `.\tools\build.ps1 -AllTests -Test`, `.\tools\build.ps1 -App`.
