# Palette & Tileset UI — RME Redux Parity Report

## Reference
- RME Redux (`REDUX-WX`) palette / tileset implementation (sunken Tibia-client slots, 8-category dog-ear corner indicator, 8-button compact palette toolbar, sorting, icon sizing, grid/list views, decay badges, cross-palette search, and rich brush hover preview).
- Target modules in TME (`ImguiMapEditor/`):
  - Data & settings: `Domain/ItemType.h`, `IO/Loader/SourceFragments.h`, `IO/ItemXmlReader.cpp`, `Services/ItemDefinitionResolver.cpp`, `Services/AppSettings.h/.cpp`
  - Brush ownership: `Brushes/Core/IBrush.h`, `Brushes/Types/{RawBrush,GroundBrush,WallBrush,DoodadBrush,TableBrush,CarpetBrush,DoorBrush}.h/.cpp`
  - Pure ImGui-free view models: `UI/Helpers/PaletteGridModel.h/.cpp`, `UI/Helpers/PaletteGridFilter.cpp`, `UI/Helpers/BrushTooltipModel.h/.cpp`, `UI/Helpers/BrushTooltipGrids.cpp`, `UI/Helpers/BrushTooltipCollector.h/.cpp`, `UI/Helpers/BrushTooltipLayout.h/.cpp`
  - Shared UI widgets & renderers: `UI/Utils/ToolbarButtons.h`, `UI/Widgets/PaletteSlotRenderer.h/.cpp`, `UI/Widgets/PaletteToolbar.h/.cpp`, `UI/Widgets/PaletteTooltipCard.h/.cpp`, `UI/Widgets/PaletteTooltipPainter.h/.cpp`, `UI/PreferencesDialogEditorSections.cpp`
  - Palette containers & wiring: `UI/Widgets/TilesetGridWidget.h/.cpp`, `UI/Widgets/TilesetGridRender.cpp`, `UI/Windows/PaletteWindow.h/.cpp`, `UI/Windows/PaletteWindowManager.h/.cpp`, `UI/Ribbon/Panels/PalettesPanel.cpp`, `Application/UIFactory.cpp`, `Controllers/WorkspaceController.cpp`

---

## Behavioral Contract

### 1. Tibia-Client Sunken Slot Grid & List Views
- **Justified Grid Layout (REDUX A1 formula)**:
  - `CellWidth = round(iconSize) + 4` (`2 px` inset per side), `CellHeight = CellWidth + (showLabels ? labelHeight : 0)` (`labelHeight >= 32 px`).
  - `stride = cellWidth + minSpacing`, `columns = max(1, (viewportWidth - minSpacing) / stride)`.
  - Single column centers horizontally (`marginX = max(minSpacing, (viewportWidth - cellWidth) / 2)`).
  - Multi-column (`columns >= 2`) keeps symmetric outer margins (`marginX = minSpacing`) and distributes inner gap remainder (`extraPixels = totalInnerGap % (columns - 1)`) evenly across the leftmost gaps (`colX(c) = marginX + c * (cellWidth + baseGap) + min(c, extraPixels)`).
- **Sunken Chrome**:
  - Pixel-snapped `1 px` `AddRectFilled` strips (top/left shadow, bottom/right lip) with `0.0f` rounding across both Dark and Light editor themes (all 16 themes via `SemanticColors::IsLightTheme()`).
  - Crisp `2 px` selection accent border (`#0078D7`) and optional `2 s` animated green pulse border on jump-to-brush navigation.
  - Optional `2 px` etched horizontal divider above 1- or 2-line centered `Typography::Role::Small` labels (UTF-8 safe ASCII `"..."` ellipsization).
- **List View (`PaletteViewMode::List`)**:
  - `ImGuiListClipper` rows (`>= 36 px` height) with `32x32` sunken slot well (`6 px` dog-ear + `12 px` decay badge), clipped/ellipsized `Typography::Role::Body` display name, and right-aligned muted `#serverId`.

### 2. Brush-Type Dog-Ear & Decay Badges
- **Dog-ear corner triangle**: drawn at bottom-left of `iconRect` inset `1 px` **after** the sprite and sunken frame (so hover and selection never hide it). Triangle leg scales smoothly with icon width: `round(6 + max(0, iconWidth - 32) * (4 / 64))` (`32->6`, `48->7`, `64->8`, `96->10`, `128->12`).
- **8-category mapping across all 17 `BrushType`s**:
  - `Ground` / `OptionalBorder` -> Green (`#55E655` dark / `#1E9B28` light)
  - `WallDecoration` -> Blue (`#5FAFFF` / `#1E7DEB`)
  - `Wall` -> Lavender (`#B4B9E6` / `#6E73A5`)
  - `Door` -> Orange (`#FFAF37` / `#D7640A`)
  - `Doodad` -> Yellow (`#FFE12D` / `#B97D00`)
  - `Table` -> Brown (`#E19146` / `#A55F1E`)
  - `Carpet` -> Magenta (`#E15AEB` / `#AF28C3`)
  - `Raw`, `Creature`, `Spawn`, `House`, `HouseExit`, `Waypoint`, `Flag`, `Eraser`, `Placeholder` -> Neutral gray (`#969BA5` / `#787D87`)
- **Decay badge**: top-left circular badge (`12..30 px`, scaled `clamp(iconW / 32, 1.0, 2.5)`) with a convex two-triangle hourglass and horizontal caps (`#F0B940` dark / `#B47800` light).
  - Resolved via `ItemXmlReader` (`decayto`, `duration`, `stopduration`) -> `ItemDefinitionResolver` (sets `ItemFlag::Decays` for any `decayTo`, including `decayTo="0"`, unless `ItemFlag::CanNotDecay` is set) -> `IBrush::collectOwnedItemIds` -> `BrushDecayIndex`.

### 3. Compact 8-Button Palette Toolbar & Global Sync
- **Row 1 (8 square `GetFrameHeight()` icon-only buttons, wrapping cleanly on narrow panels)**:
  1. `ICON_FA_ARROW_DOWN_A_Z` — Sort ascending (`By ID` / `By Name` / `Default`)
  2. `ICON_FA_ARROW_DOWN_Z_A` — Sort descending (`By ID` / `By Name` / `Default`)
  3. `ICON_FA_TAG` — Toggle labels (disabled with tooltip in List mode)
  4. `ICON_FA_MAXIMIZE` / `ICON_FA_LIST` — Tile size presets (`32`, `48`, `64`, `96`, `128`) + `List` view
  5. `ICON_FA_PAINTBRUSH` — Toggle dog-ear brush indicator
  6. `ICON_FA_HOURGLASS_HALF` — Toggle decay markers
  7. `ICON_FA_TABLE_CELLS` — Grid spacing (`Compact 2 px`, `Normal 4 px`, `Relaxed 6 px`)
  8. `ICON_FA_FILTER` — Toggle `Filter all` across all palettes & tilesets
- **Row 2**: Budgeted search input with `ICON_FA_XMARK` clear button, `Escape` (clears query and disables `Filter all`), and `Enter` (selects/jumps to `PaletteGridModel::firstEntry()`).
- **Global sync & persistence**: All `[palette]` settings (`viewMode`, `sortKey`, `sortDir`, `showLabels`, `gridSpacing` default `4`, `showDogEar`, `showDecayMarkers`, `filterAll`, `tooltipEnabled`, `tooltipDelayMs`, `tooltipTileSize` default `32` in `{24, 32, 48, 64, 96}`) and `app.paletteIconSize` (default `32.0f`) live in `Services::AppSettings`, are shared across all open `PaletteWindow`s and the ribbon `PalettesPanel` slider, and persist immediately to TOML on edit.

### 4. Filtering, Sorting, Separators & Drag-Drop Safety
- Tokenized AND search supporting `*prefix`, `suffix*`, `*contains*`, case-insensitive name/type matching, and exact Server/Client/Sort ID numeric matching; relevance-ranked when `sortKey == Default`.
- `std::stable_sort` for `ById` / `ByName` x `Asc` / `Desc` with reversed tie-breakers in `Descending`.
- `RawBrush::getName()` stays `"RAW:<id>"` as the registry key while `resolveBrushDisplayMeta()` presents `"{id} - {name}{editor_suffix}"` (appending `" (Hook South)"` / `" (Hook East)"` when applicable).
- `<separator>` sections are preserved only in unsorted, unfiltered single-tileset mode and flattened cleanly when sorted, filtered, or in `Filter all` mode.
- Drag-drop XML reordering is strictly guarded by `PaletteGridModel::canDragReorder()` (disabled when sorted, filtered, or in `Filter all` mode).
- Local tileset selector in `PaletteWindow` is disabled with tooltip when `paletteFilterAll && filterQuery` is active. Double-click or `Enter` triggers `PaletteWindowManager::jumpToBrush(paletteName, tilesetName, brush)` (opens/focuses target palette window, clears target filter, switches tileset, activates brush, scrolls, and runs the 2 s green pulse).

### 5. 1:1 REDUX-WX Brush & Item Hover Tooltip Card (`BrushTooltipModel` / `BrushTooltipLayout` / `PaletteTooltipPainter` / `PaletteTooltipCard`)
- **State Machine & Zero-Allocation Cache (`PaletteTooltipCard`)**:
  - Full REDUX-WX `HoverDelay` state machine tracking `hoveredBrush_`, `hoverStartTime_`, `shown_`, `shownStartTime_`, and `suppressedUntilLeave_`: click suppresses re-showing until the cursor leaves or switches brush; mouse wheel scroll and grid rebuild dismiss and invalidate cache.
  - Caches `TooltipCardData` + `TooltipCardLayout` keyed on `(brush, registry, clientData/itemCount, spriteFactory, sourcePalette, sourceTileset, showJumpHint, tileSize, dpiScale, fontSize, isLightTheme)` so steady hover frames perform zero heap allocations.
  - Dear ImGui `v1.93.1` tooltip chrome override (`WindowPadding = (0,0)`, `PopupBorderSize = 0.0f`, `WindowRounding = 0.0f`, transparent `PopupBg`) renders pixel-snapped 0 px-rounded 3-layer RPG bevel chrome with 8-category accent border and 2 px grooved dividers.
- **Data Model, 9 Visual Grids & Layout (`BrushTooltipModel` / `BrushTooltipGrids` / `BrushTooltipCollector` / `BrushTooltipLayout`)**:
  - Header with animated brush/item slot or 10 kitchen-tile tool/zone badges, title (`RawBrush` formatted `"{id} - {name}{suffix}"`), and `Kind  |  SID X / CID Y` subtitle (`CreatureBrush` renders as a 1-column card with South outfit preview).
  - Strict 1:1 Left `Properties` (`Light` swatch, `Minimap` swatch, `Decays` accent status for `Transforms`/`Vanishes`/`Loop`/`Invalid`/`Unknown` with `decayTo="-1"` XML override clearing OTB `ItemFlag::Decays`), plus 33-flag prioritized attributes (capped at 14, 4 semantic dot tones, automatic `Attributes` vs `Main brush`/`Others` split).
  - All 9 right-column preview grids: `Ground Variants` (1x4 + overflow) / `Variants` / adaptive `Items` (2/4/6/8 cols, 16-slot cap), `Default Autoborder` 3x3 (outer/inner) + docked `fitToPreviousHeight` 1x4 Side Corners, `Optional Border` 3x3, `Wall Layout` hollow 3x3 room composite / `Wall Pieces` + `Doors`, adaptive `Carpet Layout` (3x2 NS, 2x3 EW, or 3x3 + 1x4 Side Corners), `Table Layout` 3x1 + docked 1x3 omitting `Alone`, deduplicated Painter-sorted `Doodad` `Composite`/`Composites` (`z < 0` projection, 2D bin-packing up to 12), `Rotate to` cycle-safe chain, and `Decays to` 1x1 `800 ms` animated frame sequence with `"empty"` terminal frame and `idx/total` tag.
  - Exact `ComputeCardLayout` parity: 1-col/2-col scaling across `tileSize` `{24, 32, 48, 64, 96}`, Band-1/Band-2 horizontal synchronization, symmetric Header Surplus Distribution, and optional full-width search context footer (`From: <palette> / <tileset>` + `Double-click to jump`) only in search / `Filter all` mode.
- **Preferences UI (`PreferencesDialogEditorSections.cpp`)**:
  - `Palette Tooltips` section in Preferences -> Editor tab exposing `Show grid and palette tooltips`, `Tooltip Hover Delay` (`0.1 s`..`5.0 s` in `100 ms` steps), and `Tooltip Tile Size` (`24x24 px (Compact)`, `32x32 px (Default)`, `48x48 px (Large)`, `64x64 px (Extra Large)`, `96x96 px (Huge)`).

---

## Intentional Improvements Over REDUX-WX
1. **Direction-aware sort checkmarks**: Ascending and descending sort popups only check an item when both `sortKey` and `sortDir` match (fixing REDUX-WX showing checked state in both popups).
2. **Grid spacing TOML reload fix**: `palette.gridSpacing = 4` round-trips cleanly (`normalizePaletteGridSpacing` accepts `{2, 4, 6}`, default `4`), avoiding REDUX-WX's reload-to-2px regression.
3. **List view clipping & truncation**: List rows clip and UTF-8-safely ellipsize long names before the right-aligned `#serverId` column instead of overflowing.
4. **Full 16-theme support**: Sunken slot chrome, dog-ear colors, selection border (`#0078D7`), and tooltip attribute badges adapt to both Dark and Light editor themes (including `DocumentLight` where `FrameBg == Header`).
5. **Zero per-frame grid model allocation**: `PaletteGridModel::sync()` caches `PaletteDisplayRun`s and only rebuilds on dirty input changes, clipped through `ImGuiListClipper`.

---

## Verification
- Headless unit test targets: `PaletteGridModelTests` (`ImguiMapEditor/Tests/PaletteGridModelTests.cpp`, labels `core ui`) and `PaletteTooltipModelTests` (`ImguiMapEditor/Tests/PaletteTooltipModelTests.cpp`, labels `core ui`).
- Architecture check: `python -B tools/check_arch.py`.
