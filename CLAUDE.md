# CLAUDE.md

Rules for working in this repository (copied from section 13 of `docs/PROJECT_PLAN.md`).

- Read `docs/PROJECT_PLAN.md` first. Do not expand scope beyond the current milestone.
- Plan before coding on each milestone: list the files you will add/change and ask if anything
  is ambiguous. Prefer small, reviewable PRs.
- C++20, Qt 6, CMake. Follow Qt naming conventions. No raw `new`/`delete` outside Qt's parent-child
  ownership; prefer value types and smart pointers in `tbh_core`.
- `tbh_core` may link `Qt6::Core` only. Never include Widgets/Gui headers there.
- No network code, no telemetry, no analytics, no auto-update checks - ever. Build-time downloads
  (CMake FetchContent) are fine; runtime network access is not.
- Every user-visible edit is a `QUndoCommand`. Every calculation has unit tests with
  hand-computed expected values written in comments.
- Never present seeded library data (wire ODs, sleeving sizes) as authoritative.
- Every source file carries `// SPDX-License-Identifier: GPL-3.0-or-later`.
- All user-visible strings use `tr()`.
- Keep `docs/file-format.md` updated whenever the schema changes, and bump `schemaVersion` with a
  migration whenever a change is not backward compatible.
- Run the full test suite before declaring a milestone done. Report what was and was not verified.

## Build and test

```sh
cmake --preset debug -DCMAKE_PREFIX_PATH=/path/to/Qt/6.x/gcc_64
cmake --build --preset debug
ctest --preset debug
```

Release build: same commands with the `release` preset. Tests need `QT_QPA_PLATFORM=offscreen`
(the test presets set it). Optional screenshots for visual checks: set `TBH_SCREENSHOT_DIR` and
run the `screenshots`/`screenshot` test functions in `tests/app`.

## Status (keep this current)

- M1-M5 done and on `main`. M6 polish done (autosave/recovery, help, accessibility,
  translations scaffolding). Hands-on testing fixes on `main`: splices inside the loom
  (type a splice stub's length to place it that far from the connector, or drag it onto the
  loom), several splices side by side at one loom point (`LayoutNode::sharedRefIds`),
  Show Bundle Diameters on by default. Split view (View > Split Schematic and Layout, Ctrl+\,
  side by side or stacked; off by default), Place All for unplaced items, a splice partway
  along a run labeled with the run's total length on two lines ("N inches total" /
  "branch length", `calc::spliceRunLengthMm`), and splice stubs placed by distance that walk
  through forks along the path most of their wires take, all merged to `main`. Splices go anywhere in the loom: a typed distance can end on a bend/fork (the splice takes its place), and a splice dragged, or its lead drawn, onto any segment, branch point or other splice goes there (`LayoutView::placeSpliceOnPoint`/`placeSpliceInSegment`, `stubOfSplice`); a lead drawn onto a segment's middle branches off inside it. Views fit themselves to the drawing when a harness opens, when first shown, and on a sheet switch (`CanvasView::fitWhenShown`; resizes refit until the user zooms, pans or clicks). **M6 packaging merged to `main`** (Release workflow run by hand
  builds all four files; macOS bundle is `twisted-harness-designer.app` because Qt 6.8's
  deploy step breaks on spaces, renamed in the dmg): `ci.yml` (PRs/manual only; never add workflows that run on every push) and
  `release.yml` (on `v*` tag: AppImage built in AlmaLinux 8 for glibc 2.28, Inno Setup
  installer with per-user/all-users choice + `.tbh` association + portable zip, universal
  macOS 12+ dmg, ad-hoc signed; draft GitHub Release). Details in `packaging/README.md`.
  Unsigned by the user's choice. v0.1.0 released; v0.1.1 draft (canvas pan preferences) tagged
  from branch `canvas-pan-preferences` for testing before merge.
- M7 printable build package merged to `main`: File > Export Build Package (PDF) writes layout,
  schematic, cut list (sorted for cutting) and pinout sheets with a title block
  (`src/app/print/PdfExport.*`, rows from `src/core/bom/BuildSheets.*`); harness `partNumber`.
- Schematic sheets (KiCad-style pages) merged to `main`: sheet tabs
  above the schematic (`schematic/SheetTabBar.*`), `Schematic::sheets` plus a `sheetId` on
  placements and schematic notes (empty = first sheet; no schema bump), off-sheet wire tags
  (`WireItem::setOffSheet`), sheet edits in `EditOps` (`addSheet`/`removeSheet`/`moveSheet`/
  `moveToSheet`), PDF prints all sheets side by side then one page per sheet. Items can be
  shared across sheets (`SchematicPlacement::alsoOn`, paste onto another sheet reuses items by
  id + label, Place > Add Existing Item to Sheet); wires remember their sheet
  (`Schematic::wireSheetKey`, rules in `wireSheets()`). Tested by the user.
- Flying leads, eyelets, ring terminals and bare ends are `FreeEnd` entities (schema 2,
  `freeEnds.json`; v1 files migrate on open), placed on the schematic like splices
  (Place > Add Flying Lead F / Add Eyelet E) and wired from their leads. Merged to `main`.
- Canvas pan preferences (branch `canvas-pan-preferences`, merged to `main` with the v0.1.1
  features): Edit > Preferences picks
  an extra pan input (right drag, where a right-click without movement still opens the menu, or
  Space + left drag; middle drag always pans) and "Scroll wheel pans" (Ctrl+wheel zooms); pinch
  zooms; touchscreens: one finger = left button, two fingers pinch zoom + pan
  (`CanvasView::handleTouch`). Panning is intercepted in `CanvasView::viewportEvent` before subclasses see the mouse.
- **v0.1.1 feature set merged to `main`** (2026-11-18; built on branch `v0.1.1-features`, on `canvas-pan-preferences`;
  touch pinch/pan, pin table bulk edit + Plug P/N column, circuit IDs, Wired to column /
  Connect Pin To, connector/terminal/seal/plug library with seed data, CSV import and fit
  warnings, layout labels with covers, zip ties, backshells/strain relief, cutting a wire
  (Cut Wire Here / Replace Cut with Splice) and factory wires/connectors left out of the
  BOM for add-on harnesses; wires remember the splice/free end lead they use, `Wire::leadA/leadB`;
  schema 3). Since the draft: both cut ends of a cut share one layout point
  (`LayoutNode::sharedRefIds`, was `sharedSpliceIds`), Cut Wire Here asks the cut's distance
  along the route, cut points are labeled with the distance from the nearest factory connector,
  factory-only layout parts are faded (View > Show Factory Harness hides them) and the PDF
  prints the layout with and without them (plan section 5c). Tester requests (plan section
  5d): schematic outlines (notes with `frameSize`, Place > Add Outline, O; dragging the edge
  moves what is inside), ground/chassis/power `symbol` on splices and free ends (Add Ground,
  G), autosave status in the status bar, wire end handles, renamed circuit text follows its
  net (`renameCircuitText`), optional circuit text suggestions (off by default). Cuts placed like splices (plan section
  5e): the two cut ends know each other (`FreeEnd::pairedCutId`) and go to one layout point,
  which drags/types into a loom like a splice (`isLoomPoint`). Bug review fixes (plan 5f: factory sleeving left out of the
  BOM unless `addOnSleeving`, unplug clears the plug P/N, labels/ties follow a moved splice) and
  `main`'s example harness are included. v0.1.1 tagged from `main` for a draft release.
  Details and decisions: `docs/V0.1.1_PLAN.md`. Twisted / shielded cables (plan 5g): `Cable` entity in `cables.json` (**schema 4**), any number of conductor wires
  plus an optional shield wire, built or bought, twist take-up setting, Cables BOM tab,
  `CablePanel`; the conductors are drawn twisting around each other on the schematic
  as one loose twisted bundle along the whole route past straight leads, kept off other wires'
  lines (`CableItem`, `WireItem::setLeadsOnly`, plan 5g item f) and along layout bundles (`WireStripe::twist`),
  helix math in `ui/Twist.*`. Last feature for v0.1.1.
- **v0.1.2** (branch `v0.1.2-features`, not merged yet): a left-click in blank canvas clears the
  whole shared selection (`CanvasView::isBlankAt`/`clearSharedSelection`), right-click in blank
  canvas > Add Note at that point (`addNoteAt`, opened after the menu closes so the editor keeps
  focus), panels/toolbars saved with `QMainWindow::saveState` on close (`view/windowState`) and
  restored at startup unless Preferences > always show panels (`preferences::alwaysShowPanels`).
- Still open (not in any finished milestone): UI for manual wire route overrides (`routeSegmentIds`), keyboard-only wire/segment drawing,
  translations for languages other than English.
- User preferences: inches by default (mm/cm optional, set in Edit > Preferences); work on a
  branch per milestone and merge/push to `main` only when the user says so.

## Conventions in the code

- Model entities (Connector, Wire, Splice, LayoutNode, LayoutSegment, BomExtra) are edited only
  through `HarnessModel::insert/update/remove<T>` from undo commands
  (`app/commands/EntityCommands.h`). Compound edits that must keep references valid live in
  `app/commands/EditOps.*` (e.g. removing a connector clears layout node refs and deletes its
  wires). `io::deserializeHarness` rejects dangling references, so every edit must leave a
  loadable harness.
- Lengths are stored in mm; display/parse through `ui/Format.h` (`formatLength`, `parseLength`).
- Calculations live in `tbh_core/calc` and `tbh_core/bom` with hand-calculated tests; the shared
  fixture is `tests/core/SampleHarness.h`.
- Translations: QObject classes use `tr()`. Non-QObject files declare a local
  `class Tr { Q_DECLARE_TR_FUNCTIONS(<context>) };` and call `Tr::tr()` so `lupdate` sees the
  context. After adding plural (`%n`) strings run the `update_translations` target and fill the
  English forms in `translations/twisted-harness-designer_en.ts`.
- Tests that touch QSettings or app data call `QStandardPaths::setTestModeEnabled(true)` and use a
  `tbh-tests` organization name. Tests that create a `MainWindow` must clear
  `Autosave::recoveryDirectory()` first, or a leftover recovery file opens a modal dialog.
- Selection is shared across views via `SelectionModel`; highlight/dim is driven by
  `Highlighter` from it. Scenes never own data.
