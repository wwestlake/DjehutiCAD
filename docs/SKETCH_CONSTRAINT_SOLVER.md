# Sketch constraint solver (Advanced Sketching, Order 1)

The sequential propagation in `CadDocument::solveSketch` (four passes that moved geometry constraint by constraint, then checked) is replaced by a
simultaneous numerical solver in `Source/CadSketchSolver.h/.cpp`. `solveSketch` keeps its input checks and its mirror update and calls
`sketchsolver::solve`; the data model, the OCAF/undo path and every sketch operation are unchanged.

## Method

- **Unknowns:** every coordinate of every entity the sketch owns (line 4, circle 3, ellipse 5, Bezier 8). Mirror-derived copies follow their source.
- **Equations:** horizontal `y2 - y1`, vertical `x2 - x1`, length `|p2 - p1| - L`, radius `r - R` (diameter: `R = value / 2`), coincident (one equation per
  axis between the two named points), Fixed (every coordinate of the entity held where it is), and the three right angles of a Rectangle-tool group
  (four lines sharing a `groupId`; a rotated rectangle has no horizontal/vertical constraints to say so).
- **Method:** Gauss-Newton with minimum-norm steps from the sketch's current configuration, so the result is the nearest valid configuration and does not
  depend on the order of the constraints. Each step solves `(J Jt) y = r` over the independent gradient rows and moves by `-Jt y`; a halving line search
  guards each step. Equations are solved per connected cluster of unknowns, and gradient rows are sparse (at most 8 unknowns per equation).
- **No new dependency.** OCCT's `math_Jacobi`/`math_SVD` (used by the kinematic solver) were considered; they give a pseudo-inverse but not which rows are
  dependent, which the diagnostics need, so a small dense Cholesky and a Gram-Schmidt row reduction are used instead (about 250 lines).
- **Tolerances:** a satisfied equation has residual below 1e-9 mm; rows closer than 1e-7 (unit rows) are treated as dependent.

## What an edit holds

`mutate` records the sketches as they were before the edit (`CadDocument::sketchBaseline`); the solver compares against that sketch.

- Coordinates the edit moved are what the user asked for and are held (a vertex drag keeps the dragged point).
- Fixed geometry is held always. An edit that moves or reshapes Fixed geometry is refused, naming the constraint.
- A new or changed constraint anchors the point it names first (a line's start, a circle's centre); the solver moves the rest. A newly set dimension frees the
  geometry connected to it except that anchor, so an edit that translates a rectangle and widens it works.
- Geometry no constraint touches never moves. A sketch that already satisfies its constraints is not changed at all.

## Constraint state and diagnostics

`sketchsolver::analyze` (also `CadDocument::sketchSolveStatus`, the `cad_sketch_status` tool and a status line in the sketch panel) reduces the gradient rows in
constraint order. A row that follows from earlier rows is **redundant** when their residuals add up to its own and **conflicting** when they do not; the
earlier constraints it follows from are named. Result: `state` (`fullyConstrained`, `underConstrained`, `redundant`, `conflicting`), `degreesOfFreedom`
(unknown coordinates minus independent rows), and lists of redundant and conflicting constraints with the ids involved.

- Conflicts and non-convergence are errors: the edit is refused, the error names the constraints (for example "Conflicting constraints: Length 25 mm on line-5
  (constraint-9) conflicts with Length 10 mm on line-5 (constraint-4)"), and the sketch is untouched (the solver writes back only on success).
- Redundant constraints are accepted and reported.
- Constraints that would collapse a line to a point are refused, naming them; non-finite coordinates are refused.

## Fixed

Fixed now holds the whole entity where it is. Before, it moved the entity's first point to the origin. Sketches carry `schema` (2). A stored sketch without it
is schema 1: its Fixed geometry was already at the origin (every edit solved), so it loads unchanged and becomes schema 2 on its next solve. A sketch from a
newer schema is refused with a message.

## Surfaces

`cad_sketch_status {sketch}` returns the state; `cad_sketch_constraint` accepts the same types as before and its refusals now name the constraints. The sketch
panel shows one line ("Fully constrained.", "2 degrees of freedom remain.", or the first conflict) under Constraint.

## Checks

`djehuti_cad --cad-sketch-solver-check` (55 checks): the existing constraint types through the service, Fixed, coupled triangle, 60 random constraint
orderings, degrees of freedom, redundant and conflicting sets, degenerate input, an 80-line chain, Rectangle behaviour, sketch-driven regeneration,
undo/redo and save/reopen.

## Limits (for Order 3)

- Order 2 added arcs (seven unknowns, two implicit rows keeping each end on its circle; radius, diameter, coincident and Fixed apply) and splines (fit points are
  unknowns held by Fixed). See `SKETCH_GEOMETRY_AND_PLANES.md`. Only the seven existing constraint types exist; parallel, perpendicular, tangent, equal, midpoint, symmetric, concentric, collinear and angle are not
  implemented. Bezier ends take only coincident; ellipses take only Fixed (unverified for others).
- The three Rectangle right angles are implicit equations, not user constraints; they are not listed or removable.
- Redundancy and conflict are found by a linear (first-order) analysis at the current configuration; a conflict that exists only far from it is reported as
  "cannot all be satisfied together" with the constraints of the failed cluster.
- No on-canvas constraint glyphs, no constraint list or removal UI (Order 3).
- Solving is dense per cluster (the Gram matrix is `rows x rows`); very large single clusters (thousands of equations) would need a sparse factorisation.
- Debug build timing for an 80-line chain with 200 constraints: about 0.7 s from a rough start; a satisfied sketch is a no-op.
