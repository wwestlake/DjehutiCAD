# Sketch geometry, profiles and sketch planes (Advanced Sketching, Order 2)

All of this belongs to the main modeling sketcher (`CadDocument` sketches). The Order 1 solver (`CadSketchSolver`) is reached only through
`CadDocument::solveSketch`; Manufacturing Layout, 3MF export and the layout workspace do not reference sketches or the solver.

## New sketch geometry

| Entity | Stored as | Notes |
| --- | --- | --- |
| `point` | `x1,y1` (`x2,y2` mirror them), always `construction` | Reference geometry. Never part of a profile. Snap target. |
| `arc` | start `x1,y1`, end `x2,y2`, centre `cx1,cy1`, `radius`; counter-clockwise from start to end in the sketch's own u,v axes | Created by centre + start + end direction, or through three points. A full turn is a circle, not an arc. |
| `spline` | first fit point `x1,y1`, last `x2,y2`, interior fit points in `fit` (x,y pairs) | Cubic through all fit points (OCCT `GeomAPI_Interpolate`, C2). Closed splines are refused. |
| polygon | N `line` entities in one `poly-*` group, N coincident constraints | Regular; circumradius, rotation. A 4-sided polygon is a square group and, like a Rectangle, keeps its right angles. |
| slot | 2 `line` + 2 `arc` entities in one `slot-*` group, 4 coincident constraints | Semicircular ends. Width is two arc radii. Order 3 adds four tangent constraints and an equal-radius constraint to new slots (see `SKETCH_GEOMETRY_CONSTRAINTS.md`). |
| construction | existing `construction` flag, now settable on any entity (`cad_sketch_construction`) | Excluded from profiles; drawn dashed. |

Arcs and splines chain with lines and Beziers (end points within 1e-7 mm) into profiles. Arcs on the left-handed XZ plane are built with
axis `u x v`, so they bulge toward +v exactly as drawn.

Solver (`CadSketchSolver.cpp`): an arc has seven unknowns (both ends, centre, radius) and two implicit rows keeping each end on its circle, so a lone arc has
five degrees of freedom. `radius`/`diameter`, `coincident` (to `:p1`, `:p2`, `:c1` = centre) and `fixed` work on arcs; a spline's fit points are unknowns held by
`fixed` and moved only by editing. Order 3 adds tangent, equal, concentric and the other relations.

Editing: move, rotate, mirror (arc ends swap so the arc stays counter-clockwise, constraints remap), paste/translate, symmetry mirrors, delete,
undo/redo and `cad_sketch_position`/`dimension`/`move_point` all know the new types. Not supported: splitting an arc or spline, Lathe contour picking of arcs.

## Profiles (`CadSketchProfiles.cpp`)

1. Closed loops: line/Bezier/arc/spline chains that return to their start, plus every circle and ellipse.
2. Nesting by containment in the sketch plane (each loop is sampled; a loop is *inside* another when every sample is strictly inside it).
   A loop inside an even number of loops is an outer boundary; inside an odd number it is a hole of the smallest loop around it; inside a hole
   it is an island again. A rectangle containing a circle therefore extrudes with a hole.
3. Each outer boundary becomes one planar face (`BRepBuilderAPI_MakeFace` on the sketch plane, holes added, orientation repaired by `ShapeFix_Face`,
   validated with `BRepCheck_Analyzer`). Extrude, Cut, Revolve and Replication use these faces; Revolve no longer rebuilds holes itself.
4. Loops that cross each other without containment stay separate faces and are united by the feature, as before.

Diagnostics (the feature is refused and the message names the entities): an open chain ("Sketch profile is open: line-3, line-4 ... the chain ends at (x, y)"),
a loop that touches the loop around it, a loop that crosses itself or a hole, an arc/spline that cannot be built.

## Sketch planes (`CadSketchPlanes.cpp`)

A sketch is 2D in its own (u, v) axes; its plane is placed in 3D by `CadSketch::plane`:

| `plane` | Frame comes from | Follows? |
| --- | --- | --- |
| `XY` `XZ` `YZ` | origin planes + `offset` | fixed |
| `FACE` | persistent face token on `supportFeature` (+ `offset`, `planeSpin`) | **yes** (associative) |
| `REF` | construction plane or coordinate system `planeReference` (+ `offset`, `planeSpin`) | **yes** (associative; the reference may itself follow a body) |
| `CUSTOM` | stored `frame` (origin, u, normal; v = normal x u) | **no** - placed once |

`CUSTOM` planes are either *free* (no `alignedTo`) or *aligned once* to a face, edge, vertex, sketch, construction reference or three points; `alignedTo` records
what ("aligned once to face box-1/top, rotated 45 deg about u (does not follow it)"). `cad_sketch_plane` and `sketchPlaneInfo` always report
`associative` and `relationship`, so a one-time alignment is never presented as associative. Asking for `associate: true` on anything but a face or construction
plane, or with a rotation/shift/flip, is refused with the reason and what to do instead (an angled construction plane made with `cad_reference`).

### Specification (`createSketchPlane` / `setSketchPlane` / `cad_sketch_plane`)

```
{ "mode": "free" | "align" | "points" | "reference",
  "base":  { "type": "origin" (plane XY|XZ|YZ) | "world" | "face" (feature, face) | "construction" (id) | "sketch" (sketch)
             | "edge" (feature, edge, at start|mid|end: plane perpendicular to a straight edge) | "vertex" (feature, vertex) | "point" (position) },
  "origin": [x,y,z] | { a base: move the origin there }, "rotation": [rx,ry,rz] (free planes, extrinsic X,Y,Z, degrees), "normal": [..], "uDirection": [..],
  "points": [[..],[..],[..]],
  "relation": "parallel" | "perpendicular" | "angle", "angle": deg, "about": "u" | "v" | "normal" | {type:"edge",feature,edge} | {direction,through},
  "rotate": [ {axis, angle} ... ], "offset": mm (along the normal), "shift": [du,dv], "spin": deg (about the normal), "flip": bool,
  "reference": "<construction id>", "associate": bool }
```

`setSketchPlane` with no `base` edits the sketch's own plane (tilt, move, spin); on a `FACE`/`REF` sketch, a spec holding only `offset`/`spin` adjusts it and it
keeps following. Every call is one undoable command; a refused call changes nothing. The viewport shows the placed plane's U/V axis marks; the task panel's
Create Sketch form offers Free plane, Aligned to the selected face (one-time) and the existing Selected face (associative, now with offset and spin), and a
selected sketch's panel has a Plane section (relationship, origin, normal, move/spin/tilt, align to the selected face).

## Persistence and versions

Sketch `schema` 3 is written only for a sketch that uses a point, arc, spline, `CUSTOM`/`REF` plane, spin or a face offset; every other sketch is still
written as schema 2, so earlier builds read it. Older builds refuse a schema 3 sketch with a clear message rather than misreading it. New stored fields:
`frame`, `alignedTo`, `planeReference`, `planeSpin` (sketch), `fit` (spline), `cx1,cy1` (arc). Coordinates are stored with 17 decimals (about 1e-12 mm for tiny values).

## Checks

`djehuti_cad --cad-sketch-order2-check` (105 checks): each new geometry type created, edited, constrained, undone, mirrored, saved and reopened; profiles with
holes, islands, slot-shaped holes, touching/open/self-crossing diagnostics, Cut with a ring, Revolve with a hole; free, 45 degree, hinged-about-an-edge,
perpendicular, offset, three-point, vertex and construction planes with exact 3D placement of the extruded solids; associative versus one-time behaviour when
the body changes; save/reopen, undo/redo; the Order 1 solver on an angled plane. `--cad-sketch-toolbox-check` also drives the new tools through the canvas.

## Limits

- Spline interior fit points are moved by editing only (arc/spline relationships are in Order 3, see `SKETCH_GEOMETRY_CONSTRAINTS.md`).
- No on-canvas drag gizmo for planes: plane placement is numeric/form based (GUI plane inspector and new tools were compiled and driven through the panel/canvas
  checks, not exercised with the mouse in a running window).
- Edge/vertex references use the body's current edge/vertex index, which is not persistent, so they can only be one-time alignments.
- A closed (periodic) spline is not supported; use a spline plus a line or arc.
- Lathe contour selection ignores arcs; Sweep paths accept arcs and splines.
