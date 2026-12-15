# Component appearance and exploded views

Engineering Order "Component Appearance and Exploded View Controls" (2026-12-04). Both features are
**presentation only**: they change how the model is shown, never how it is built or simulated.

## 1. Component appearance (colour)

Appearance is the colour a part is drawn with. It is separate from the physical material (density, strength) and from
the filament chosen for printing; assigning a colour never changes either.

* One implementation: `CadDocument::setAppearanceColours`, the same operation the Colour dialog uses. A change shows in
  the viewport at once, is **one undo step**, and is saved with the project (manufacturing record, `appearance`).
* A colour belongs to a body (a feature). Instances of one body share its colour (the four wheels are one body).
* Sketches cannot be coloured.

### Agent tool `cad_appearance`

| Action | Arguments | Result |
| --- | --- | --- |
| `get` | `ids?` | `parts` (feature, name, colour `#RRGGBB` or null, instances) and `assemblies` (id, name, instances) |
| `set` | `ids` + `colour`, or `assignments:[{ids, colour}]` | colours applied in one undo step; `null`/empty colour clears |
| `clear` | `ids`, or `all:true` | restores default appearance |

`ids` may be feature ids, instance ids, assembly group ids (colours every member) or unique names. Colours are
`#RRGGBB` or a colour name. Unknown ids or colours fail with the reason and change nothing.

## 2. Exploded views

An exploded view moves parts apart **for display only**. Placements, joints, couplings, constraints, the motion solution,
interference checks and every export (STL, 3MF, drawings, layout) keep the real assembled geometry. Picking and
manipulation use the displayed positions.

* Views are presentation data in their own document container; they take part in undo/redo and save/open.
* Algorithm: each explosion unit moves away from the middle of the scope, in proportion to its own offset from that
  middle. The farthest unit moves exactly `distance` mm (default 150); nearer units move less; neighbours keep their
  order. `axes` weights X, Y, Z (`[0,0,1]` = vertical lift, `[1,1,1]` = radial).
* Scope: `instances` and/or `assemblies` (both empty = every instance), so one subassembly can explode alone.
  `together` lists assembly groups that move away as one rigid piece.
* `overrides` add a displacement in mm to single instances (stored per view).
* Display state (current view, amount 0..1, running animation) is transient and is not saved. Restoring always
  returns the exact assembled positions.

### UI

View menu, **Exploded View...**: view list, New view, name, distance, amount slider, scope (whole assembly or one
group), together, axis toggles, per-part offsets; **Explode** and **Assemble** animate (about 1.5 s, eased).

### Agent tool `cad_explode`

`state`; `create {name, distance, axes, instances, assemblies, together, overrides}` returns `id`;
`update {id, ...}` (`overrides`: instance -> `[dx,dy,dz]` mm or null; `clearOverrides`); `get`/`preview {id}` (view and
the displacement of every instance at full explosion); `delete {id}`; `show {id, amount}` (immediate);
`animate {id, to, seconds}` (returns at once; poll `state` until `animating` is false); `restore {seconds?}`; `stop`.

## 3. Verified (2026-12-04, Debug build, RoboBuggy v2: 66 instances)

* Set, get, undo, redo and clear of a single-part colour; a group colour (`Lights`: lamp housing and lamps) and an
  assembly colour (`Drivetrain`); the shared wheel body colour.
* Colour and exploded-view data survive save and reopen (checked on a scratch copy; the v2 project was not saved).
* Whole-assembly explosion, per-instance override, subassembly-only explosion (`Drivetrain`, 5 instances, vertical
  lift), animate to 1 and back, `restore`. The mechanical interface revision stayed 269 through all of it.
* File > New clears views; opening a document resets the display to assembled.
* Recorded through Djehuti Movie with a **window** source on the DCAD window (project
  "DCAD Appearance and Explode Verification"). Movie reported a bounded-queue overflow on this Debug build and
  retained 17.2 s of the take.

## 4. Known limits

* Joint axis markers are drawn at the true joint positions, not at the exploded positions.
* Instances of one body share one colour (per-instance colour is not part of this order).
* No automatic collision-free routing: the distance and axes are the author's choice.
* The Exploded View dialog was compiled and opened without error but its layout was not visually inspected; all
  behaviour above was exercised through the agent tools that the dialog calls.
