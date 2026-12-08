# Manufacturing Layout, printer profiles, colours and the Bambu Studio project

Manufacturing Layout is a primary working environment, a centre tab of the main window next to CAD Workspace and Craft Designer
(Window > Manufacturing Layout, or Edit > Manufacturing Layout... in the CAD workspace). It follows the structure of a slicer's Prepare view:
a real 3-D scene of build plates with the actual parts on them, and integrated panels instead of a dialog.

## The workspace

* **3-D scene.** Every plate is a 3-D surface (with a frame and its restricted areas) on the slicer's virtual plate grid, so the whole project is
  visible at once. The parts are the real solids, in their colours, resting on the plates. The active plate's build volume is outlined.
  The scene is rendered by the same `Viewport3D` as the CAD workspace: orbit with left-drag on empty space, pan with right-drag or Shift-drag,
  wheel to zoom, Top and Iso views, All plates and Focus plate.
* **Direct manipulation.** Click a part to select it (Ctrl-click adds or removes). Left-drag a selected or unselected part to move it across the
  plate; dropping it over another plate moves it to that plate (off every plate it goes to the nearest one and is flagged). Selected parts show
  a planar gizmo: X and Y arrows to move, a ring to turn about Z (Ctrl snaps). Keys: Del deletes copies, Ctrl+D copies, R / Shift+R turns 90 degrees,
  arrows nudge by the snap distance (Shift x10), A arranges, F focuses the active plate, Ctrl+A selects the plate, Esc clears the selection.
  Right-click a part or plate for a context menu (duplicate, delete, rotate, move to plate, colour, add/duplicate/rename/remove plate, arrange).
* **Panels.** Toolbar: Arrange all / free, Align, Distribute, Grid, Snap, Copy, Delete, Rotate, views, Update from CAD, Export. Left: printer
  selection with its source, spacing and snap, the parts and quantities list (the + / - buttons change the number of copies), and the plates list
  with add, duplicate, remove and rename. Right: the selected part's position, rotation and orientation, its colour (swatch, hex entry, named
  colours, a live colour picker, "CAD colour" to inherit again), and the Bambu export (project metadata option and the explicit filament mapping).
  Below the scene a plate strip shows every plate with its part count and a red mark when something is wrong.
* **Clear indications.** Parts outside the plate, taller than the printer, overlapping, or in a restricted area are tinted red and listed in the
  status line; plates with problems are marked in the strip and in their label.
* Every change is one undoable document command; the workspace follows the document (undo, redo, open, CAD edits).

## Interactive corrections (first user testing)

* **Quantity.** The quantity field is a text field: type a number (0 to 999) and press Return or leave the field. The + and - buttons remain.
  A number outside 0 to 999 is refused with a message and the old value stays.
* **Several component types.** The inspector acts on every component type in the selection (copies picked in the scene, or rows picked in the parts
  list with Ctrl/Shift). A typed quantity applies to all of them; + and - step each by one, so 7 and 3 become 8 and 4. When the quantities differ the
  field is empty and shows "mixed". Colour and orientation apply to all selected types; the name applies to one, and its field is disabled otherwise.
  The title above the inspector names the selected components.
* **Restoring parts.** "Add parts" (toolbar) puts one copy of every part that has none back on the active plate and brings in parts the CAD model gained.
  After deleting every copy the parts stay in the list (quantity 0) and stay selected, so a quantity can be typed straight away. "Update from CAD" still
  only adds parts that are new to the layout and drops parts that no longer exist; deleted copies stay deleted (its tooltip says so).
* **Undo and redo.** Layout edits were already undoable document commands; the keys never reached them (root cause: the workspace did not handle
  Ctrl+Z / Ctrl+Y, and no key listener caught them when focus was outside the 3-D view). Ctrl+Z, Ctrl+Y and Ctrl+Shift+Z now work with focus in the
  view, in the parts list, or nowhere, while the tab is showing; text fields keep their own text undo. Undo and Redo buttons are in the toolbar.
  The layout shares the one document history with CAD edits.
* **Names.** Each part has an optional manufacturing name (inspector, "Name"), saved in the layout and used in the parts list, labels and the exported
  object names. The CAD feature is never renamed, the name stays with its part id through "Update from CAD", and clearing the field shows the CAD name again.

## Build plate presentation (grid, units, surfaces, information card)

* **Coordinate grid** (toolbar-independent toggle "Plate grid", saved in the layout). Graph-paper lines on every plate that is on screen: minor 1 mm,
  major 10 mm, reference 50 mm (inches: 0.1 in, 1 in, 5 in). The X axis (y = 0) and Y axis (x = 0) through the plate's front-left origin have their
  own colours; the origin is marked "(0, 0)". Edge labels show coordinates at 10/50/100 mm style steps spaced at least 44 px apart. The level of detail
  follows the zoom: 1 mm lines appear only when they are at least 7 px apart, then 10 mm, then 50 mm only. The lines are viewport inspection lines in
  world coordinates (they stay on the plate while the camera moves) and are not scene geometry or export data.
* **Units.** Millimetres are stored and exported; a display unit (mm or in) is saved with the layout and changes the displayed and typed coordinates,
  spacing and snap, grid steps and labels, and the printer note. Imperial uses imperial intervals, not relabelled millimetres. The unit keys "mm" / "in"
  are those of the export dialog's units; the application had no other display-unit setting to reuse. The export plan is identical for either unit.
* **Build surface.** Chosen per plate, independent of the printer ("Surface" selector, "Custom...", "All plates"). Printer profiles stay authoritative for
  machine size, height and restricted areas. For Bambu printers the list is Bambu Studio's bed types (Cool Plate, Engineering Plate, High Temp Plate,
  Textured PEI Plate); Bambu's machine profiles publish no size, coating or temperature for them, so those are shown as not specified. Custom surfaces
  (name, maker, coating, compatible materials, bed temperature range, usable area) are saved in the project. Usable area is informational: arrangement
  still follows the printer's bed.
* **Information card** (toggle "Plate info"). BUILD PLATE nn, printer, surface, dimensions, usable area and origin, plus maker, coating, compatible materials and
  bed temperature when the surface gives them, in the display unit. It is drawn beside the plate (left, right, above or below, wherever it fits clear of
  every plate); when there is no room it shrinks to one line. It is a screen annotation, not geometry.
* **Persistence.** Surface per plate, custom surfaces, display unit, grid and card visibility are part of the layout record (OCAF container 12). Older
  projects load with millimetres, grid and cards on and no surface.

## Architecture (four separate layers)

| Layer | Where | Knows about |
| --- | --- | --- |
| CAD geometry and assembly | `CadDocument` features, instances, materials | nothing about plates or printers |
| Manufacturing layout | `mfg::Layout` in `CadManufacturing.h`, stored in OCAF container 12 | part ids, plates, poses, quantities, colour overrides, a printer id |
| Printer specifications | `mfg::PrinterProfile`, `mfg::PrinterCatalog` | bed, height, restricted areas, capabilities, data source |
| Printer-specific export adapters | `exportAdapter` on the profile; `bambu-3mf` writer in `CadExport.cpp` | Bambu Studio project metadata |

The layout never changes the CAD model and carries no Bambu keys. A new adapter needs a new profile `exportAdapter` value and a writer;
the layout and the arrangement do not change. Layout edits are undoable document commands (no geometry rebuild).

## Parts

The parts are the physical solids the exporter would write: visible solid bodies and the instances of instanced bodies. Feature history,
sketches and consumed Boolean operands are not parts. Each part has a quantity (the number of copies on plates), a lay-flat orientation
(multiples of 90 degrees about X and Y), and per copy a free turn about Z and a position on a plate. Copies rest on the plate (lowest point at Z = 0).

## Arrangement

Automatic arrangement works on the 2-D footprint of each oriented part: the convex hull of its projected mesh, not its bounding box.
For each copy (largest footprint first) it searches the printable region bottom-left, trying the four right-angle turns and the turns that put
the longest hull edges on the X axis, and keeps the position with the lowest top extent. A copy must be inside the bed, outside restricted areas
and at least the configured spacing from every other copy on the plate (separating-axis test between hulls; slightly conservative at corners).
When a plate is full a new plate is added. Parts taller than the printer in their orientation, or larger than the bed, are left in place and
reported. No 3-D stacking or volumetric packing. Manual positions can be edited after arranging; "Arrange new / free" only places copies that
are not currently valid. Alignment (six modes), distribution, grid and snap tools act on the selected copies on one plate.
Limit: a concave part's notch is not used (hull), so a hook-shaped part wastes the space inside the hook.

Issues are shown in the workspace (red outline) and listed: outside the build area, taller than the printer, overlapping, in a restricted area,
or its CAD part no longer exists (use "Update from CAD").

## Printer profiles

Built-in profiles come from Bambu Studio's own printer profiles (`resources/profiles/BBL/machine`, bambulab/BambuStudio on GitHub, master branch;
newest commit touching them was b32c8e68c3, 2026-09-22; retrieved 2026-10-27). Each profile records its source and version.

| Profile | Bed (mm) | Height | Restricted areas | Notes |
| --- | --- | --- | --- | --- |
| Bambu Lab P2S | 256 x 256 | 256 | none | printable_height 256, bed_exclude_area empty; also wiki.bambulab.com P2S FAQ |
| Bambu Lab P1S | 256 x 256 | 256 | 18 x 28 front-left corner | profile exclude area; height from published specifications, verify |
| Bambu Lab X1 Carbon | 256 x 256 | 256 | 18 x 28 front-left corner | same note as P1S |
| Bambu Lab A1 | 256 x 256 | 256 | none | |
| Bambu Lab A1 mini | 180 x 180 | 180 | none | |
| Bambu Lab H2D | 350 x 320 | 325 | x < 25 and x > 325 | two nozzles; each reaches only part of the bed (profile extruder_printable_area 0..325 and 25..350); the restricted strips are the area outside the overlap, derived from the profile |

Not included because their values were not verified from the source: H2S, X1E, P1P and others. Custom profiles (id, manufacturer, model, bed,
height; restricted areas through the catalog JSON) are saved in `%APPDATA%/DjehutiCAD/printer-profiles.json`; built-in profiles are protected.

## Colour, material and filament

* Material: the engineering material (PETG - Standard, TPU 95A), unchanged.
* Colour: the intended appearance. A CAD part has a default appearance colour (document record); the layout may override it per part
  (manufacturing colour). Colours are RGB with hex entry, named colours and a custom colour picker. Different parts with the same material
  can have different colours. Parts without a colour use the 3D view's default.
* Filament: the slicer's filament number for a material, supplied explicitly in the export (`PETG - Standard = 1; TPU 95A = 2 external`).
  Nothing is guessed from a colour, a material name or an AMS slot.
The 3D workspace draws each part in its appearance colour; selection and pick highlights still win.

## Bambu Studio project export

Written (standard 3MF first, Bambu metadata second; the option is on by default and can be turned off):
* Geometry: one mesh object per physical part, one build item (instance) per copy, with its position and orientation as the build transform.
* Materials and colour: one standard `basematerials` entry per (material, colour): the material name, and the colour as its `displaycolor`
  (neutral grey when no colour was chosen).
* Plates: each plate sits on the slicer's virtual plate grid (columns = ceil(sqrt(plates)), spacing 1.2 x the bed size, rows toward -Y),
  the layout seen in `Benchy_RC.3mf`. Without Bambu metadata the plates are still apart on that grid, but a plain 3MF cannot name plates.
* `Metadata/model_settings.config` (the structure in `Benchy_RC.3mf`): `<object id>` with `name` and, when mapped, `extruder`;
  `<plate>` with `plater_id`, `plater_name`, `locked` and one `<model_instance>` (`object_id`, `instance_id`) per copy.
* The printer profile name in the 3MF description.

Not written, deliberately: `project_settings.config` (printer and filament presets), thumbnails, the `assemble` block, `identify_id`, per-object
colour for Bambu, AMS or external-spool assignment. Bambu Studio uses the printer selected in the slicer and the filament list of its project.
Bambu Studio does not read basematerials colours; an object's colour in the slicer is the colour of its filament.

## Verification

* `--cad-layout-check` (towel-holder assembly): profiles and sources, extraction, hull footprints, arrangement across plates with spacing, height
  and restricted-area handling, plate and pose operations, alignment tools, save/reopen, undo, colours, and the exported 3MF (plates, instances,
  filament numbers, positions, geometry, materials, colours).
* `--cad-layout-workspace-check` (real window, real GPU): the towel-holder layout in the 3-D workspace. Checks the scene (plate surfaces, 22 instances,
  colours, every copy resting on its plate) and the GPU capture (metallic blue housings, black inserts, grey plates), focusing a plate, picking a
  part with a click, selecting and dragging it with pointer events, dropping it on another plate, the rotate gizmo, copy, delete, undo and the
  red flag for a part dropped off the plates. Screenshots are written to `build/layout-workspace-check/`.
* `--cad-layout-app-check`: the application window has the Manufacturing Layout tab, the Window menu entry and the Edit menu command.
Not covered: native mouse input (the pointer events are delivered to the viewport directly) and opening the exported file in Bambu Studio itself.

## Physical build plate, printed grid, identification tab and toolbar

- **Plate as an object.** Every plate is scene geometry: a stepped steel body with a 6 mm rim around the printing surface, the surface set 0.4 mm proud of the rim, and a tab on the +X side. The surface colour follows the plate's chosen surface (textured PEI, smooth PEI, cool, engineering, high temp, unspecified/custom).
- **Printed grid.** The graph paper is flat strip meshes lying 0.06-0.18 mm above the surface (minor, major, reference, X axis, Y axis), clipped to the printable area. Being scene geometry, parts occlude it and it follows the plate in any camera move. Line width is about the same number of pixels at any zoom (half-octave buckets); the level of detail (1 mm / 10 mm / 50 mm, or 0.1 / 1 / 5 in) is chosen from the on-screen scale and the grid is rebuilt when it changes. X axis is red, Y axis green. Edge coordinate labels and the (0, 0) marker are screen-space overlay text on the rim.
- **Identification tab.** A tab per plate reads `PLATE 01 - TEXTURED PEI` (or `SURFACE NOT SET`), taken from the plate's surface. The tab is a mesh, its text lies on its label face; neither is exported. The "Plate tab" toggle replaces the earlier floating information card.
- **Toolbar.** One grouped icon toolbar (plate, arrangement, objects, view, manufacturing) built from the same icon buttons as the CAD toolbars. Each icon drives the existing command and mirrors its enabled state; Grid, Tab and Snap show active state. The printer and surface selectors live in the plate group.
- Nothing above is part of the layout geometry or of the 3MF export.

### Grid contrast, rim numbering and engraved tab lettering

- The printing surface is about 12% darker; the 1 mm, 10 mm and 50 mm lines are brighter in that order, axes stay red (X) and green (Y).
- Ticks and numbers are engraved on the bottom and left rims as plate geometry (a small stroke font): 0, 1, 2, ... per 10 mm along the bottom edge (left to right) and 1, 2, ... up the left edge (the origin is numbered once). Zoomed far out they step to every 50 mm; in inches they count inches. Verified: the layout origin is the bottom-left printable corner in top view, X right, Y up, so nothing about placement or export changed.
- The tab text (`PLATE 01 - TEXTURED PEI`) is engraved on the tab's label face in the same way and is rebuilt when the plate's surface changes. "PEI" names drop the word PLATE; other names keep it (`ENGINEERING PLATE`).
- The earlier screen-space edge labels, origin marker and tab text were removed.

## Source parts, model synchronisation and orientation

**What is manufactured.** The layout's parts are CAD bodies chosen by the user. `Sources...` lists every solid body of the model, told apart as
*finished* (visible and not an input of any other feature), *intermediate* (an input of a Boolean, cut, hole, fillet, text and so on) and *hidden*, with a
tick for the ones that are manufactured. Until the user chooses, the layout takes the finished bodies only; the choice is then stored
(`sourcesChosen`) and only the chosen bodies are used. Adding, removing or changing sources is one undoable step; a removed source leaves with its copies.

**Identity.** Layout parts are keyed by the model's feature (or instance) id and never by name, so renaming a body changes only what is displayed.
The earlier "empty layout after editing" had a different cause: an edit that consumes a body (a cut that removes the bottom, a Boolean, a fillet)
produces a new feature id, so the layout pointed at a dead id, the new body appeared only after Update, and Update dropped the old copies and added a
default part, losing quantity and orientation.

**Following edits.** A source that is hidden because other features consumed it is followed to the single body made from it, keeping quantity,
orientation, name, colour and every pose. The link is shown at once but stored only with the next edit or **Update from Model** (a timer must not write a document
command, which would end the Redo history). With several successors the source is reported as ambiguous. A deleted body or one without solid geometry stays in the
layout as a missing source, with its copies, and the status line and the Sources dialog say so in plain words; it can be removed on purpose. **Update from Model** re-reads
the geometry, adds new finished bodies (unless the sources were chosen) and reports what it did.

**Orientation and replication.** Orientation belongs to the part, not to a copy: `orientX` and `orientY` (any angle; see the 3-D placement section below; applied before the free
turn about Z) apply to every copy, so quantity changes keep it and replicas need no manual rotation. **Flip over** turns the selected parts 180 degrees
about X (a hollow part printed open end down). Layout orientation never changes the CAD model.

**Automation.** `cad_layout` (state, update, set_sources, add_source, remove_source, set_quantity, set_orientation, flip, arrange, capture, compose,
sources_image) and `tools/cad_api/layout_workflow.py`. Checks: `--cad-layout-source-check` (39 checks).

## Property inspector and full 3-D placement

The right-hand panel is a scrolling inspector in five sections: **Part** (selected name, manufacturing name, CAD source, quantity), **Position** (X, Y, Z with the coordinate reference stated; Apply position, Place on plate, Revert), **Orientation** (rotation about X, Y, Z in degrees, +/-90 buttons, Reset orientation, Flip over, and a box choosing whether a turn is shared by every copy of the part), **Appearance** and **Export properties** (Bambu Studio metadata, material and printer profile). Every field has a visible label and a unit.

Coordinates are plate coordinates: origin at the plate's front-left corner, X right, Y toward the back, Z up. X and Y are the centre of the part's footprint; Z is the height of its lowest point above the plate. Orientation is `Rz(z) . Ry(y) . Rx(x)` about the fixed plate axes (X first, then Y, then Z). Typing angles, the +/-90 buttons, the toolbar, the keys and the viewport rings all edit the same three angles; a ring turn is composed with the current orientation and then read back as X, Y, Z. Any angle is allowed, including compound angles.

Raising a part is never undone for you: only **Place on plate** (key P, toolbar) lowers it, so that the lowest point of the transformed geometry touches the surface, keeping orientation and X, Y. PageUp/PageDown raise or lower the selection. Tilted or overhanging parts are valid (they need supports, which are outside this feature). Placements are flagged only when they lie beyond the printable X/Y area, exceed the printer height, intersect another part, or sink below the plate surface.

Viewport: the selected part shows arrows for X, Y and Z translation and rings for rotation about X, Y and Z (Ctrl snaps to the snap size and 15 degrees). All edits are undoable layout commands in the document history, are saved with the document, and are exported as each copy's exact build transform. Replicas keep their own position and height; the shared orientation applies to all copies when "every copy" is ticked, and a copy can also be tilted on its own. None of this touches the CAD model.

`cad_layout` actions: `select_item`, `set_pose` (x, y, z, rotZ), `set_rotation` (x, y, z, allCopies), `turn` (axis, degrees, allCopies), `place_on_plate`, `reset_orientation`; item state reports `z`, `rotX`, `rotY`, `rotation`. Checks: `--cad-layout-source-check` (63 checks including compound rotation, Place on Plate, validation, undo/redo, replicas, export transforms, save/reopen); live workflow `tools/cad_api/layout_pose_workflow.py`. Screenshots are in `docs/images/layout-pose/`.

## Toolbar tooltips and 3MF material assignment

**Tooltips.** Every workspace has its own hover-tip window that answers only for the components inside it. Manufacturing Layout had none, so no control in it (toolbar, inspector, panels) ever showed a tip. `CadLayoutWorkspace` now owns one (`CadTooltipWindow`). Each toolbar icon's tip reads "Name (shortcut): what it does" and toggles state which way a click goes. Automation: `cad_layout` `tooltip` (optionally with `key`, and `path` to save an image of the tip window) asks the same window for a control's tip and puts it on screen. A real hover is only shown while DjehutiCAD is the foreground application (a JUCE rule); the automation lookup applies the same scope rule without that condition.

**Filament numbers in the Bambu project.** Bambu Studio links an object to a filament only through the object's `extruder` number in `Metadata/model_settings.config`: the 1-based position in the project's filament list. It does not read material names or colours, and a 3MF written by another program carries no filament list, so the list (types, colours, presets) stays the slicer's. What DjehutiCAD controls is the number written per object. Three things used to leave it out:

1. The map from CAD material to number was a free-text field the user had to fill every time; empty meant no numbers at all, and its example ("PETG - Standard = 1") matched no material in the document. Materials without a typed number now take the next free number in the order they first appear in the layout, the numbering is shown under Export properties ("Filament 1 = ... (parts, copies)"), a typed name that matches nothing is called out, and the typed map is kept with the layout (undoable, saved, reopened). Layout `filamentMap` (text); `cad_layout` `set_filament_map`.
2. A body made from another (a cut, a fillet, a Boolean) lost the material when the model was edited, because the assignment stayed on the body it was made from. A part with no material of its own now uses the material of the body it was made from (the first operand or target, never a tool body); the inspector says so.
3. Copies of a part were written as instances of one shared object. Bambu Studio splits instances into independent objects when it opens a file but keeps the object's settings on the first copy only, so on opening 19 of 20 objects had the default filament. Every copy is now its own object with its own name and filament number. Parts that still have no material are named in the export warnings.

Verification: the exported project of the towel-hanger layout opens in Bambu Studio with 10 OuterHousing objects on filament 1 and 10 RubberGripper objects on filament 2. `--cad-layout-source-check` has 15 material checks (inheritance, derived numbers, typed override, unmatched names, persistence, warnings).

Limitations: the slicer's project must have the filaments in the order shown (filament 1 PETG, filament 2 TPU); DjehutiCAD does not write filament presets, colours or AMS slots because they depend on the printer profile in the slicer. Numbers derived by first appearance are a convenience, not a statement about which filament is loaded: set the map when the project's order differs.
