# Geometric sketch constraints (Advanced Sketching, Order 3)

Everything here belongs to the main modeling sketcher. The constraints are equations of the Order 1 simultaneous solver (`CadSketchSolver.cpp`), reached only
through `CadDocument::solveSketch`; Manufacturing Layout has no part in it. All calculations are in the sketch's own (u, v) coordinates, so a sketch on a
free 45 degree plane, a face or an origin plane solves identically.

## Constraint types

`CadSketchConstraint { id, type, firstEntity, secondEntity, thirdEntity, value }`. Entity tokens are an entity id (`line-3`) or one of its points
(`line-3:p1`, `:p2`, arc `:c1` = centre, spline `:p1`/`:p2` = the ends). A circle's, ellipse's or point's bare id is its centre / position.

| type | first | second | third | value | equations |
| --- | --- | --- | --- | --- | --- |
| `parallel` | line | line | | | sin(angle between) = 0 |
| `perpendicular` | line | line | | | cos(angle between) = 0 |
| `collinear` | line | line | | | parallel, and the second's start lies on the first's line |
| `equalLength` | line | line | | | `|L1| = |L2|` |
| `equalRadius` | circle / arc | circle / arc | | | `r1 = r2` |
| `concentric` | circle / arc / ellipse | same | | | centres coincide |
| `tangent` | line, circle, arc or spline end | circle, arc, line or spline end | | | see below |
| `midpoint` | point token | line | | | point = midpoint of the line |
| `symmetric` | point token | point token | line id, `axis:x` or `axis:y` | | the pair is mirrored in the axis |
| `angle` | line / arc | line (omit for the horizontal axis, or for an arc's sweep) | | degrees | directed angle first to second = value |
| `pointOn` | point token | line, circle, arc, ellipse or Bezier | | | point lies on it |

Tangent forms: line and circle/arc: the centre's signed distance from the line equals the radius (the side is kept as drawn). Circle/arc and circle/arc:
centre distance is `r1 + r2` (outside) or `|r1 - r2|` (inside), whichever the geometry is closer to. A circle's tangent is to its full circle, as in other CAD
systems; with a coincident endpoint this is end-to-end tangency. Spline end with line, circle/arc or another spline end: see Splines.

`angle` is signed and measured counter-clockwise from the first line's direction (start to end) to the second's, so `-30` and `330` differ only by
the wrap; an arc's angle is its counter-clockwise sweep. `pointOn` a line uses the infinite line; on an arc it uses the arc's full circle (staying within the
sweep is left to the geometry). A point on a spline is not available yet (remaining work, below).

### Which geometry moves
A new or changed relation keeps its reference geometry where it is and moves the rest: the first named piece for most relations; the line or curve for
`midpoint` and `pointOn` (the point moves); the axis and the first point for `symmetric`. If that cannot be satisfied the solver retries letting everything move,
and only then reports the conflict. Coordinates an edit itself changed (a dragged vertex, a typed value) are always held.

## Geometry-specific behaviour

* **Arcs** keep their ends on the circle (two implicit rows), so tangent / concentric / equal radius / angle never leave an invalid arc. An arc whose radius would
  collapse to zero is reported as a conflict naming the constraints.
* **Slots** are created with four coincident joins, four `tangent` constraints (each straight side to each end arc) and an `equalRadius` between the end arcs:
  five degrees of freedom (centre line and width). Changing a radius, dragging a cap centre or an end keeps it a slot.
* **Polygons** are created with a construction circle, a `pointOn` for every corner and `equalLength` between neighbouring sides: four degrees of freedom
  (centre, size, turn), still regular after a corner is dragged. Size it with the circle's radius.
* **Mobility**: when freedom exists the solver first tries holding the reference geometry and all sizes exactly, then only sizes, then a weighted
  minimum movement (sizes and references stiffer), then plain minimum movement. A long vertex drag (committed once on release) is followed in up to 40
  steps from the old position so a slot cannot flip into crossing tangents.
* **Rectangles** keep `horizontal`/`vertical`, joins and dimensions. Rotating one removes the absolute drivers and leaves explicit `perpendicular` constraints
  between its edges (visible and editable). Legacy rectangle groups with none still get the old implicit right angles.
* **Splines** are described next.

## Splines

A fit-point spline follows its fit points. A `tangent` constraint naming a spline end (`spline-2:p2`, or just `spline-2`, which picks the end nearest the other
geometry) makes that end's direction explicit: the unit direction is stored in the spline's `cx1,cy1` (start) / `cx2,cy2` (end), starts at the end's current
direction, is an unknown of the solver (with a unit-length row), and the curve is interpolated with it (`GeomAPI_Interpolate::Load`). The constraint is then
`direction x line = 0`, `direction . radius = 0` (circle/arc) or `direction x other direction = 0` (spline end to spline end, G1 continuity). Add `coincident`
for the joint. Fit points are never disturbed by a tangent constraint; moving the geometry it follows turns the end direction. The explicit direction is
saved, transforms with rotate / mirror, and is kept if the constraint is deleted (the spline keeps its shape).

## Solver

* New equations are written once and differentiated exactly with forward-mode dual numbers (no numeric differentiation).
* Newton steps keep the chosen independent rows between iterations (re-chosen if a step fails) and use a Levenberg-Marquardt style damping ladder before
  giving up; non-finite results are rejected; a failed solve leaves the sketch exactly as it was.
* The report adds `constrainedEntities` / `freeEntities` (geometry whose every coordinate is determined) and, for each redundant or conflicting item, the
  geometry (`entities`) as well as the constraints.
* Redundancy and conflict detection are unchanged in method (row space of the gradients, in constraint order): a relation that repeats what others imply is
  reported `redundant`, one no configuration can satisfy is refused as `conflict`, naming the constraints it conflicts with.

## Editing and API

`CadDocument` / `CadCommandService`: `addSketchConstraint(..., thirdEntity)`, `deleteSketchConstraint`, `setSketchConstraintValue` (length, distance, radius,
diameter, angle), `sketchConstraintList` (every constraint with description, `state` ok|redundant|conflict, entities, plus the solve report). Every call is one
undoable command and a refused call changes nothing. Agent tools: `cad_sketch_constraint` (new types, `third`), `cad_sketch_constraints`
(`action` list | delete | value), `cad_sketch_status` (new fields).

## User interface

* The Select tool's panel has a **Geometric constraints** section: a state line (fully / under-constrained with the free geometry, redundant, conflicting),
  an angle field, a mirror choice, and one button per relation (11). Geometry is picked as usual: click one entity, Shift-click the next; Shift-click a vertex
  to pick a point. The relation is inferred from the picks and the panel says what is missing otherwise.
* Every non-joint constraint is drawn on the canvas as a glyph chip near the geometry it acts on (`//`, `|_`, `--`, `T`, `@`, `=`, `R=`, `M`, `<|>`, `on`,
  angle value, `H`, `V`, `F`, dimensions), coloured by state (teal ok, amber redundant, red conflicting). Fully constrained geometry is drawn green.
* Clicking a chip (or its row in the **Constraints** list) selects the constraint: its geometry is highlighted, the panel shows its description and the
  reason it is redundant / conflicting, an editable value for dimensions and angles, and **Delete constraint** (also the Delete key).

## Persistence

Sketch schema 3 is written when a sketch has any Order 3 constraint (or an Order 2 feature); stored constraints gain `thirdEntity` (only when set). Earlier
builds refuse a schema 3 sketch with a clear message. Slots made in Order 2 (before these constraints existed) are unchanged and have no tangents.

## Checks

`djehuti_cad --cad-sketch-order3-check` covers every type and combination above, slots after width edits and cap drags, polygons, rectangles, spline end
tangency and continuity, conflicts and redundancy, the editing API, undo/redo, save/reopen, two free rotated planes and a 60-circle coupled chain.

## Remaining work (actionable)

* Point on a **spline** (needs the solver to evaluate the interpolation, or a parametric spline representation).
* **Curvature (G2) continuity** and spline-specific constraints beyond tangency (end curvature, fit-point pinning by relations).
* Tangency formulations use exact joint forms when curves share a coincident end (perpendicular to the radius, centres collinear with the joint) because the
  distance forms are stationary there; sin/cos parallel and perpendicular forms were replaced by angle-modulo-pi forms for the same reason (their gradient
  vanished at the opposite orientation, so a horizontal line could not be made parallel to a vertical one or reported usefully).
* `tangent` between an **ellipse** or **Bezier** and other curves; `equalLength` for arcs / curves (arc length); `symmetric` for whole entities in one step
  (today: pairs of points); `midpoint` of an arc.
* Order 2 slots made before this order do not gain tangents automatically; an upgrade command for them would add the five constraints.
* Canvas picks cover one entity plus any number of Shift-clicked vertices; a marquee that applies a constraint to many selected pairs at once is not built.
* Dimension-expression and parameter management (names, formulas) is Order 4.
