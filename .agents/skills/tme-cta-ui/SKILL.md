---
name: tme-cta-ui
description: >-
  Use when designing, implementing, refactoring, or reviewing Dear ImGui dialogs,
  modals, footers, dashboards, confirmations, forms, toolbars, or typography in
  ImguiMapEditor/UI/ and Presentation/. Enforces Pattern A vs Pattern B CTA
  ordering, icon-only toolbar rules, Verdana 3-role typography, and ASCII-safe labels.
---

# TME UI, CTA Button Ordering & Typography Standards

Repository-committed UI standard for Dear ImGui `v1.93.1-docking`.

## 1. Context-Aware CTA Button Ordering

### Pattern A - Grouped Dialog / Modal Action Cluster
Use for Settings, Client Config, Properties, Add/Edit modals, and Confirmations where buttons sit in a tight right-aligned cluster:

```text
[ Primary / Positive Action(s) ]  [ Secondary Action(s) ]  [ Cancel / Close / Dismiss ]
```

- Progressive positive actions lead left-to-right: `[Apply] [Save] [Close/Cancel]`, `[Save] [Save & Close] [Close/Cancel]`, `[OK] [Cancel]`, `[Create] [Cancel]`, `[Delete] [Cancel]`, `[Apply] [Defaults] [Close]`.
- `Cancel` / `Close` / `Dismiss` / `Keep Editing` is **strictly last on the right** - never immediately left of `Save` / `OK` / `Delete`.
- **Uniform sizing**: compute shared sibling width with `UI::Utils::computeClusterButtonWidth` and right-align with `UI::Utils::alignRightCluster` (`ImguiMapEditor/UI/Utils/UIUtils.h`). Use `renderAccentButton`, `renderNeutralButton`, and `renderSubtleDismissButton`.

### Pattern B - Full-Window Split Footer
Use for Startup / Welcome dashboards, multi-step wizards, and fullscreen workflows separated by a wide spacer or status bar:

```text
[ Exit / Back ]          [ Status Icon + Message / Progress ]          [ Secondary / Modifier ]  [ Primary CTA ]
```

- Anchor `[Exit]` / `[Back]` on the **far left**, status/progress centered, and modifiers/secondary actions (`[Auto-Match]`, `[ ] Force Load`) leading into the **primary CTA on the far right** (`[Load Map]`, `[Next]`, `[Finish]`).

### Quick Reference Table

| Context | Pattern | Left-to-Right Order |
| --- | --- | --- |
| Save / Edit modal | Pattern A | `[Apply] [Save] [Close/Cancel]` or `[Save] [Save & Close] [Close/Cancel]` |
| Settings / Preferences | Pattern A | `[Apply] [Defaults] [Close]` or `[OK] [Apply] [Cancel]` |
| Create / Add modal | Pattern A | `[Create] [Cancel]` |
| Destructive confirmation | Pattern A | `[Delete] [Cancel]` or `[Discard Changes] [Keep Editing]` |
| Mismatch / Recovery | Pattern A | `[Convert & Load] [Load Anyway] [Cancel]` |
| Startup / Welcome dashboard | Pattern B | `[Exit]` \| `[Status]` \| `[Auto-Match] [ ] Force Load [Load Map]` |
| Multi-step wizard | Pattern B | `[Back]` \| `[Step]` \| `[Next]` (final: `[Finish]`) |

## 2. Emphasis, Labels & Keyboard Ergonomics
- **Primary CTA**: accent fill (or destructive red for irreversible actions) with `>= 4.5:1` contrast text.
- **Secondary actions**: neutral filled/tinted styling.
- **Cancel / Close / Exit**: subtle/muted styling; bind `Esc`. Bind `Enter` to primary CTA only on non-destructive forms.
- Use concrete verbs (`Delete Item`, `Save Changes`), never vague `Yes` / `No`.

## 3. Toolbar Button Labeling
- **Compact panel headers & inline field actions**: uniform square `ICON_FA_*` icon-only buttons (`ImVec2(frame_h, frame_h)`) with descriptive hover tooltips using `ImGuiHoveredFlags_AllowWhenDisabled`.
- **Top-level window / Startup command bars** (ample horizontal width): **Icon + Text** buttons.

## 4. Typography & ASCII-Safe Strings
- Single font family everywhere: **`Verdana`** (fallback to ImGui default only in headless CI if `verdana.ttf` is absent).
- Maximum **3 font sizes** via `ImguiMapEditor/UI/Core/Typography.h` (`Typography::ScopedFont`):
  - `Role::Small` = `Base - 2.0f`
  - `Role::Body` = `Base` (default for readable text, menus, toolbars, buttons, inputs, tables, tabs)
  - `Role::Title` = `Base + 2.0f` (rare primary titles only)
- **Never** call `ImGui::SetWindowFontScale(...)`.
- Keep UI labels **ASCII-safe** (`-`, `|`, `...`, or `ICON_FA_*`) - avoid Unicode em-dash, en-dash, middot, ellipsis, or bullet glyphs that render as `?` under fallback fonts.
- Sanitize dynamic labels (filenames, profile names) containing `##` via `UI::Utils::escapeImGuiLabel` (`ImguiMapEditor/UI/Utils/UIUtils.h`).
