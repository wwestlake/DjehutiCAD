# Controlled mesh generation, object visibility and sketch references

## Mesh generation

DjehutiCAD's exact solids (OCCT) remain the only source of truth. Meshes are derived, on copies of the geometry, by OCCT's `BRepMesh_IncrementalMesh`;
generating or exporting a mesh never changes the document, a feature or a placement.

### Settings (`CadMeshQuality`, used by Export and by `cad_mesh`)

| Setting | Meaning |
|---|---|
| `chordal_mm` | Largest distance between the mesh and the true surface, in millimetres (0.001 to 1). With `relative` it is a fraction (0.001 to 0.5) of each edge's or face's own size. |
| `angular_deg` | Largest angle between neighbouring facet normals along a curve (0.5 to 45). |
| `relative` | Use `chordal_mm` as a fraction of the feature size, so a small part and a large part get proportionate meshes. |

| Preset | chordal | angular | Use |
|---|---|---|---|
| `detail` (High detail) | 0.005 mm | 3 deg | rendering, and as the source of normal-map baking |
| `fine` / `high` | 0.01 mm | 5 deg | fine printing |
| `standard` / `medium` | 0.05 mm | 15 deg | default |
| `low` | 0.2 mm | 28 deg | draft |
| `game` (Game resolution) | 0.04 relative | 25 deg | lower-polygon mesh for real-time use |

Every level is produced in the same millimetre scale and orientation from the same geometry. Reducing the density does not remove modeled
features; automatic feature suppression and game-asset simplification are deliberately not part of this.

### Reporting: `cad_mesh`

`cad_mesh {levels: ["game", "standard", "detail"], parts?: [...]}` meshes the parts at each level and reports, per level and per part, triangles,
vertices, mesh volume against the exact volume (percent error) and the mesh bounding box against the exact one (mm). It writes no file.
`cad_export` takes the same `quality`, `chordal_mm`, `angular_deg` and `relative` arguments, and its reply records them. The Export dialog offers
High detail and Game resolution, a Relative option for custom tolerances, and a **Count triangles** button (measured on a worker thread).

Supported export formats are unchanged: 3MF, binary STL, STEP (no mesh), glTF/GLB, OBJ+MTL and PLY. Meshes are closed, outward-oriented and
checked before writing; shaded formats carry the face normals.

## Object visibility

Visibility is display state only. It never suppresses a feature, never changes a calculation, persists in the document, and hidden objects stay
available to modeling. Controls: the Hide/Show button on the selected object's form (bodies and sketches), the tree eye and right-click menu, and the
View menu commands Hide Selected (H), Show Selected, Isolate Selected and Show All Objects, also reachable as `cad_ui` commands `hideSelected`,
`showSelected`, `isolateSelected`, `showAllObjects`, `toggleSelectedVisibility`. Each is one undoable step, including for multi-selections.

## Sketch references

A new sketch is framed on its own (empty) content, so references chosen afterwards could lie outside the view and appear only after leaving and
reopening the sketch, which frames the content again. Choosing references now reframes the view when none of them is in it. The extents used for
framing were also wrong for straight edges (JUCE's rectangle union ignores empty rectangles, which a horizontal or vertical line is), so only the
first such edge counted; they are now built from minima and maxima and include solid edges.

## Verification

`--cad-mesh-check` (40 checks, writes `build/cad-mesh-check-*.png`), `--cad-sketch-reference-check` (78, including the reported workflow and the
visibility commands), `tools/cad_api/visibility_workflow.py` (drives the running application).
