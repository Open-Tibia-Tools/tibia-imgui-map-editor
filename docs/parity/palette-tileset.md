---
status: active
doc_kind: parity-contract
layer: [UI, Domain, IO, Services, Brushes]
owner: UI
last_verified_commit: 8092ea9c
last_verified_date: 2027-01-01
oracle: "REDUX-WX"
test_targets: [PaletteGridModelTests, PaletteTooltipModelTests]
---

# Palette & Tileset UI — RME Redux Parity Contract

## Reference

- Oracle: RME Redux (`REDUX-WX`) palette and tileset UI (sunken Tibia-client slots, 8-category dog-ear corner indicator, 8-button compact palette toolbar, sorting, icon sizing, grid/list views, decay badges, cross-palette search, and brush hover preview card).
- Primary modules:
  - Data & settings: `ImguiMapEditor/Domain/ItemType.h`, `ImguiMapEditor/IO/Loader/SourceFragments.h`, `ImguiMapEditor/IO/ItemXmlReader.cpp`, `ImguiMapEditor/Services/ItemDefinitionResolver.cpp`, `ImguiMapEditor/Services/AppSettings.h`
  - Brush ownership: `ImguiMapEditor/Brushes/Core/IBrush.h`, `ImguiMapEditor/Brushes/Types/RawBrush.h`
  - Pure ImGui-free view models: `ImguiMapEditor/UI/Helpers/PaletteGridModel.h`, `ImguiMapEditor/UI/Helpers/PaletteGridFilterRunner.cpp`, `ImguiMapEditor/UI/Helpers/BrushTooltipModel.h`, `ImguiMapEditor/UI/Helpers/BrushTooltipGrids.cpp`, `ImguiMapEditor/UI/Helpers/BrushTooltipCollector.h`, `ImguiMapEditor/UI/Helpers/BrushTooltipLayout.h`
  - Shared UI widgets & renderers: `ImguiMapEditor/UI/Utils/ToolbarButtons.h`, `ImguiMapEditor/UI/Widgets/PaletteSlotRenderer.h`, `ImguiMapEditor/UI/Widgets/PaletteToolbar.h`, `ImguiMapEditor/UI/Widgets/PaletteTooltipCard.h`, `ImguiMapEditor/UI/Widgets/PaletteTooltipPainter.h`, `ImguiMapEditor/UI/PreferencesDialog.cpp`
  - Containers & wiring: `ImguiMapEditor/UI/Widgets/TilesetGridWidget.h`, `ImguiMapEditor/UI/Widgets/TilesetGridCellRenderer.cpp`, `ImguiMapEditor/UI/Windows/PaletteWindow.h`, `ImguiMapEditor/UI/Windows/PaletteWindowManager.h`, `ImguiMapEditor/UI/Ribbon/Panels/PalettesPanel.cpp`, `ImguiMapEditor/Application/UIFactory.cpp`, `ImguiMapEditor/Controllers/WorkspaceController.cpp`

---

## Behavioral Contract

### 1. Sunken Slot Grid & List Views
- **Justified Grid Layout**: `CellWidth = round(iconSize) + 4`, `CellHeight = CellWidth + (showLabels ? labelHeight : 0)` (`labelHeight >= 32 px`). Single column centers horizontally; multi-column keeps symmetric outer margins and distributes remainder pixels across leftmost inner gaps.
- **Sunken Chrome**: Pixel-snapped `1 px` `AddRectFilled` strips with `0.0f` rounding across all 16 themes via `SemanticColors::IsLightTheme()`, `2 px` selection accent border (`#0078D7`), optional `2 s` green pulse on jump-to-brush, and optional `Typography::Role::Small` labels with ASCII `"..."` ellipsization.
- **List View**: `ImGuiListClipper` rows (`>= 36 px`) with `32x32` sunken slot well (`6 px` dog-ear + `12 px` decay badge), clipped display name, and right-aligned `#serverId`.

### 2. Brush-Type Dog-Ear & Decay Badges
- Bottom-left triangle drawn **after** sprite and sunken frame (`32->6`, `48->7`, `64->8`, `96->10`, `128->12`).
- 8 color categories covering `Ground`/`OptionalBorder` (green), `WallDecoration` (blue), `Wall` (lavender), `Door` (orange), `Doodad` (yellow), `Table` (brown), `Carpet` (magenta), and utility/entity/raw/zone/placeholder types (neutral gray).
- Top-left decay hourglass badge (`12..30 px`) resolved via `ItemXmlReader` -> `ItemDefinitionResolver` (`ItemFlag::Decays` for any `decayTo` unless `CanNotDecay`) -> `BrushDecayIndex`.

### 3. Compact 8-Button Palette Toolbar & Global Sync
- Row 1: 8 uniform square `GetFrameHeight()` icon-only buttons (sort asc, sort desc, labels toggle, tile sizes `32/48/64/96/128` + List, dog-ear toggle, decay toggle, spacing `2/4/6 px`, `Filter all`).
- Row 2: search input with clear button, `Escape` clear, and `Enter` jump/select.
- All `[palette]` settings persist in TOML via `Services::AppSettings` and synchronize across open `PaletteWindow`s and ribbon controls.

### 4. Filtering, Sorting, Separators & Drag-Drop Safety
- Tokenized AND search (`*prefix`, `suffix*`, `*contains*`, exact Server/Client/Sort ID numeric matching).
- `std::stable_sort` for `ById`/`ByName` x `Asc`/`Desc`.
- `RawBrush::getName()` stays `"RAW:<id>"` internally while UI formats `"{id} - {name}{editor_suffix}"`.
- `<separator>` sections appear only in unsorted, unfiltered single-tileset mode; XML drag-drop reordering is gated by `PaletteGridModel::canDragReorder()`.

### 5. Hover Tooltip Card
- `HoverDelay` state machine with click suppression until leave/switch, wheel/rebuild dismiss, and zero-allocation steady-hover caching keyed on brush/registry/data/size/DPI/font/theme.
- Dear ImGui `v1.93.1` transparent bevel chrome, Left `Properties` (Light/Minimap swatches, Decays, up to 14 prioritized flags), 9 right-column preview grids (Ground Variants, Default Autoborder, Optional Border, Wall Layout, Carpet Layout, Table Layout, Doodad Composites, Rotate to, animated Decays to), and optional `From: <palette> / <tileset>` footer in search/`Filter all` mode.
- Configured under `Preferences > Editor > Palette Tooltips`.

---

## Intentional Improvements Over REDUX-WX
1. Direction-aware sort popup checkmarks (requires both `sortKey` and `sortDir` match).
2. TOML reload fix keeping `palette.gridSpacing = 4` default.
3. Clipped UTF-8-safe List view row truncation.
4. Full 16-theme dark/light support.
5. Cached `PaletteGridModel::sync()` with `ImGuiListClipper`.

## Verification
- `PaletteGridModelTests` and `PaletteTooltipModelTests` (`ctest -LE gpu`).
- `python -B tools/check_arch.py`.
