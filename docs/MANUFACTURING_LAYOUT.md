# Manufacturing Layout, printer profiles, colours and the Bambu Studio project

Edit > Manufacturing Layout... arranges the physical parts of a finished CAD model on build plates and exports the arrangement
as a Bambu Studio project (3MF). Colours are chosen per part (right-click a body > Colour..., or Colour... in the body panel).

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

`--cad-layout-check` (towel-holder assembly): profiles and sources, extraction, hull footprints, arrangement across plates with spacing, height
and restricted-area handling, plate and pose operations, alignment tools, save/reopen, undo, colours in the 3D workspace, and the exported 3MF
(plates, instances, filament numbers, positions, geometry, materials, colours). Not covered: opening the file in Bambu Studio itself.
