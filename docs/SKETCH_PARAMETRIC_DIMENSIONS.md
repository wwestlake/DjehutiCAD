# Parametric dimensions, named parameters and expressions (Advanced Sketching, Order 4)

Everything here belongs to the main modeling sketcher and its document. Dimensions are equations of the Order 1 simultaneous solver; parameters live in the
CAD document and flow through the one existing `CadDocument::mutate` transaction (evaluate, solve, rebuild solids, write OCAF), so there is no second history
or regeneration system.

## Units and precision

* Stored geometry is always millimetres; stored angles are degrees on constraints and radians inside expression values. Existing documents are unchanged.
* The expression engine (`CadExpression.h/.cpp`) tracks physical dimensions: every value is a quantity with exponents of length and angle. `3 mm * 2` is a
  length, `3 mm * 2 mm` an area, `sin(30 deg)` a plain number, and `3 mm + 2 deg` is an *invalid units* error.
* Length units: `um mm cm m in ft mil`. Angle units: `deg rad` (and the degree sign). A unit follows a number or a parenthesised value (`(a + b) mm`).
* A plain number is read in the consuming dimension's default unit (millimetres for a length, degrees for an angle).
* Display settings (`CadDisplaySettings`: length unit mm cm m in ft, angle unit deg rad, decimals for each) change only how values are shown. A bare number
  typed in the UI or API is written with the display unit before it is stored (`5` while inches are shown is stored as `5 in`), so switching the display unit
  never changes the meaning of anything already stored, and displayed precision is independent of stored precision (full `double`).

## Expressions

Grammar, lowest to highest precedence: `a + b`, `a - b`; `a * b`, `a / b`; unary `-`/`+`; `a ^ b` (right associative); number [unit], parameter name,
`function(args)`, `(expr) [unit]`. Constants: `pi`, `e`, `tau`. Functions: `sin cos tan` (angle argument), `asin acos atan` (plain number, give an angle),
`atan2 hypot min max` (same-kind arguments), `sqrt abs round floor ceil sign pow exp ln log log10`.

Diagnostics (plain language, with the character position where there is one; nothing is substituted for a failed expression):
unknown parameter / function, circular dependency (the cycle is named: `a -> b -> a`), division by zero, invalid units (adding a length and an angle, a
non-integer power of a dimensioned value, `sin(30)`), non-finite results, domain errors (`sqrt` of a negative number, `asin(2)`, `ln(0)`), syntax errors,
and values that make an invalid dimension (zero or negative length, radius below 1e-6 mm, angle outside -360..360).

## Named parameters

`CadParameter { name, expression, description }`, stored in the document (`parameters` in the JSON form, container tag 13 in OCAF, so undo/redo and
save/reopen include them). Names are letters, digits and underscores, start with a letter or underscore, and cannot be a unit, function or constant.
`CadDocument` API (each one undoable command; a failure changes nothing):

| call | effect |
| --- | --- |
| `addParameter(name, expression, description)` | new parameter; evaluated with everything else |
| `setParameter(name, expression, description)` | edit; every dependent dimension is re-evaluated, sketches re-solved, solids rebuilt |
| `renameParameter(name, newName)` | rewrites every parameter expression and dimension expression that uses it |
| `deleteParameter(name)` | refused while a parameter or dimension uses it (the users are named) |
| `parameterReport()` | values (mm / radians / number), kind, display text, error, `usedBy`, and the evaluation order |
| `evaluateExpression(text, as)` | checks an expression without storing it |
| `setDisplaySettings(...)` | display units and decimals only |

Evaluation order is deterministic: definition order, with each parameter evaluated after everything it uses (depth first). Dependencies are tracked by the
names an expression uses.

## Dimensions

Driving dimensions are sketch constraints (`CadSketchConstraint`) of these types; `expression` (optional) is the authority and `value` its last result:

| type | geometry | equation |
| --- | --- | --- |
| `length` (`distance`) | a line | length = value |
| `radius`, `diameter` | circle or arc (slot caps, polygon construction circle) | r = value, r = value / 2 |
| `angle` | a line (to the horizontal), two lines, an arc (its sweep) | directed angle = value |
| `hdistance`, `vdistance` | two points (line ends `line-3:p1`, centres `arc-2:c1`, points, circle centres) | x2 - x1 = +-value, y2 - y1 = +-value; the drawn direction is kept |
| `pdistance` | two points | aligned distance = value |
| `linedistance` | a point and a line | signed perpendicular distance = +-value on the drawn side; the line is the reference, the point moves |

Slots are dimensioned by the radius of an end cap (width) and an aligned distance between the cap centres (length); polygons by the diameter of their
construction circle, or the length of a side; rectangles by their width and height distances (existing numeric dimensions keep working and accept formulas).
All of it is solved in sketch-local coordinates, so XY, XZ, YZ and free planes behave identically.

Reference dimensions (`CadSketch::referenceDimensions`) never enter the solver. Their value is always measured from the geometry on demand (`sketchsolver::measure`),
so they update by themselves, are drawn in parentheses with a grey dashed style, and survive save/reopen and regeneration. A reference dimension cannot be given a value.

Switching mode: driving to reference is always allowed and leaves the geometry where it is. Reference to driving takes the measured value; it is refused
(`over-constrain` message, nothing changed) when the sketch is already determined there. For the same reason a new driving dimension that would be redundant is
refused with the advice to add it as a reference dimension.

A numeric edit through the older paths (`setSketchEntityDimension`, `setSketchConstraintValue`, the entity panel) replaces the dimension's expression by the
typed number. A value typed as a plain literal (`12 mm`, `45 deg`) is stored as a number; anything else is stored as an expression.

## Propagation and transactions

`applyParameters` runs inside the `mutate` of every parameter or dimension edit: parameters are evaluated in order; each dimension expression is evaluated and
range checked; each sketch whose values changed is re-solved with the previous state as the edit baseline (so the reference geometry stays put and the solver
moves the least); the usual rebuild then regenerates dependent solids. Any failure (evaluation, validation, solver conflict, rebuild) restores items,
sketches, parameters and display settings and aborts the OCAF command, so geometry and solids are exactly as before and undo/redo stay one step per edit.

## Persistence

Sketch schema 3 is written when a sketch has reference dimensions, a dimension expression or a moved label (older builds refuse it with a clear message).
Constraint JSON gains `expression`, `labelU`, `labelV` (only when set); sketches gain `referenceDimensions`; the document gains `parameters`
`{ version, parameters: [{ name, expression, description }], display }`. Documents from before Order 4 load unchanged.

## User interface

* **Dimensions** (Select tool panel): choose a dimension type or leave *Auto*, type a value or formula (empty = the current size), press *Dimension (driving)* or
  *Reference dimension*. Auto reads the selection: a line gives its length, a circle or arc its radius, two lines an angle, two Shift-clicked vertices (or
  points, circle/arc centres) an aligned distance, a vertex and a line a perpendicular distance. The panel states what it will create or what is missing.
* **Annotations** on the canvas: extension lines, dimension lines with arrowheads, radius/diameter leaders, angle arcs, and a label pill. Driving labels are
  teal (amber redundant, red conflicting), reference labels grey in parentheses, a formula is marked `fx`, the selected one orange. They are computed in
  sketch coordinates and drawn upright in screen space, so they stay legible on rotated planes. Dragging a label repositions the annotation (stored as an
  offset, one undo step).
* Selecting a dimension (label or list row) shows its value or formula, *Apply value*, *Make reference / Make driving* and *Delete* (also the Delete key).
* **Parameters** (Model panel and Select tool panel): display units and decimals; the list of parameters with values (errors in red); name / formula /
  description fields; *Add*, *Check expression*, *Update selected (rename / edit)*, *Delete selected*. The selected parameter's value, kind and everything that uses it
  are shown.
* Automation: `cad_parameters` and `cad_sketch_dimensions` agent tools; `CadCommandService` passthroughs for every call above.

## Checks

`djehuti_cad --cad-sketch-order4-check` covers the expression engine, parameters and diagnostics, every dimension type, reference dimensions and mode switching,
regeneration of an extruded solid, transactional failure, undo/redo, save/reopen (native and JSON), display units, free rotated planes and the Order 2 geometry.

## Remaining work (actionable)

* Dimension annotations are drawn and dragged, but a dedicated canvas Dimension tool (click geometry, drag to place, type the value in place) is not built; the
  panel's Dimension section is the tool today. In-canvas typing of a value on the label is also future work.
* Parameters are limited to dimensions and other parameters; extrude depth, revolve angle, hole and pattern values could take parameters through the same
  `applyParameters` pass.
* Parameter units are fixed to the quantity kinds in `CadExpression` (length and angle); area/volume parameters evaluate but only length and angle consumers exist.
* Symmetric/diameter-through-point dimensions, dimension of a spline's length or an ellipse's axes, arc length dimensions.
* Spreadsheet-style parameter tables, import/export, groups and unit-aware plain `mm/s` style compound units.
* Carried forward from Orders 2 and 3: advanced curve constraints (point on spline, G2), persistent references, viewport plane manipulation, spline editing, solver scalability.

## Parametric 3D features (Order 5)

Feature properties are driven by the same expressions and parameters as sketch dimensions. `CadFeatureExpression { feature, property, expression }` entries live in
`CadDocument::featureExpressions`, are stored in the parameters container (OCAF tag 13, `featureExpressions`; undo/redo and save/reopen come with it) and are
evaluated by `applyParameters`, inside the same `mutate` transaction, after the sketches have been re-solved. The feature keeps its evaluated number, so documents
with plain numeric features load and behave exactly as before; the expression is the authority only for the properties that have one.

| feature | properties | rule |
| --- | --- | --- |
| extrude, cut | `depth` | length > 0, at most 1,000,000 mm |
| revolve | `angle` | the Revolve validator's range (0 < angle <= 360 deg) |
| hole | `diameter` `depth` `headDiameter` `headDepth` `countersinkAngle` `u` `v` | `readHoleParameters` validation (style rules included) |
| linearPattern | `count1` `count2` `spacing1` `spacing2` | counts whole, 1..256, 2..256 positions; spacing > 0 |
| circularPattern | `count` `angle` | count whole, 2..256; 0 < angle <= 360 deg |

* A count must evaluate to a dimensionless whole number; `2.5`, `n / 2 = 1.5` and `3 mm` are rejected, never rounded. Write a dimensionless parameter as `3 ea`
  (a bare parameter value reads as millimetres).
* `setFeatureExpression(feature, property, expression)` (empty releases the property), `featurePropertyList(feature)`, agent actions `feature_list` / `feature_set` on
  `cad_parameters`, and the **Parameters** section of the feature inspector (formula or value per property, evaluated result, *Apply parameters*; only edited fields are applied).
* Parameter rename rewrites feature expressions; deleting a parameter used by a feature is refused and names it; `usedBy` lists `feature / property`.
* The older numeric edit paths (`setDimensions`, `holeCommand`, `replicationCommand` update, `updateRevolve`) release the expression of a property whose number they actually change.
* A failed regeneration names the feature (`Name (id): cause`) and restores everything.
* Check: `djehuti_cad --cad-feature-parameters-check`.

Not parameterized: box/cylinder/fillet/chamfer sizes, mirror (no numeric property), through-all hole depth (ignored), revolve axis, hole position through the sketch system
(holes are positioned by face U/V, which accept expressions but are not sketch dimensions), sweep/loft/gear/other modeling features.

## Order 6: sketch-positioned holes, atomic edits, JSON interchange

- **Sketch-positioned holes.** A hole may carry `sketch` + `sketchEntity` (a point, circle, arc or ellipse centre of a solved sketch that lies in the hole's face plane, e.g. a sketch attached to that face). The centre is re-read from the solved sketch at every regeneration, so sketch dimensions and parameters move the hole. U/V remain the default; U/V expressions are refused while a sketch drives the position, and clearing the reference (`sketch:""`, `sketchEntity:""`) freezes the hole where the sketch put it. The sketch cannot be deleted while a hole uses it. Unresolved or off-plane references are rejected without changing the document.
- **Atomic apply.** `setFeatureExpressions(feature, edits)` (inspector *Apply parameters*, agent `feature_set` with `properties`) applies all edited fields in one transaction: one undo step, whole-edit rejection on any failure, unchanged expressions preserved.
- **JSON interchange.** The versioned JSON carries the `parameters` block (parameter definitions, `featureExpressions` as feature/property/expression, display settings) plus the hole sketch reference. Import runs through the normal load path, validates the expressions, and a rejected import leaves the open document (and its OCAF application) untouched.

## Order 7 - Sweep verification and parameters

The solid Sweep (`cad_sweep`, Modify > Sweep) already existed: a closed sketch profile swept along a connected sketch path (lines, arcs, splines, beziers), with transport / Frenet / fixed-binormal orientation, roll, controlled twist (straight paths) and round / right / transformed corners. Profile and path are stored as sketch ids, are part of the geometry signature, block deletion of the referenced sketches, and regenerate when their sketches, dimensions or parameters change.

Order 7 adds: sweep `rollDegrees` and `twistDegrees` as feature parameters (formulas and named parameters, atomic multi-field edits in the inspector and `feature_set`; a direct edit of a value releases only that formula), and `--cad-sweep-check` (straight, multi-segment and curved paths, invalid / disconnected / branched / self-intersecting / degenerate input, rollback and undo, parameters, native and JSON round trips, rejected imports, agent / FRust host calls).
