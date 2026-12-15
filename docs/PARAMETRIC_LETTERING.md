# Parametric lettering

Lettering is a native feature type, `text`, stored through the shared modeling command boundary (`CadDocument::modelingCommand("text", ...)`),
so it takes part in the feature history, OCAF persistence, Undo/Redo, export and Manufacturing Layout like any other modeling feature.

## Parameters

| Parameter | Meaning |
|---|---|
| `text` | The string. Line breaks start new lines (up to 600 characters and 12 lines). |
| `font` | `sans` (PT Sans), `condensed` (PT Sans Narrow), `monospaced` (Share Tech Mono), `stencil` (Allerta Stencil). |
| `heightMm` | Capital-letter height, 0.3 mm and up. |
| `spacingPercent`, `lineSpacingPercent` | Extra tracking and baseline pitch, as a percentage of the height. |
| `align` | `left`, `center` (default) or `right` about the anchor point. |
| `operation` | `extrude` (standalone solid), `emboss` (raised on the target), `engrave` (cut into the target), `inlay` (recess plus a separate lettering solid). |
| `depthMm` | Thickness, raised height, engraving depth or recess depth. |
| `clearanceMm` | Inlay only: the lettering solid is inset by this on every side of the recess. |
| `target` | The body to emboss, engrave or recess. |
| `reference` | `{type: XY \| XZ \| YZ \| face, feature, face, reverse}`; with `face` the text is centred on the face. |
| `uMm`, `vMm`, `rotationDegrees` | Offset of the anchor on the plane and rotation about its normal. |

The Text tool (Modify toolbar, Create menu) edits the same parameters with the usual Preview, Apply and Cancel. The `cad_text` agent tool
and the local API use the same command.

## Inlay

An inlay is two features created in one document transaction: the recess (`operation: inlay`) and the matching letter solid
(`operation: inlay_body`, `inlayOf` = the recess). One Undo removes both and one Redo restores both. Editing the recess regenerates both,
and deleting the recess deletes its lettering solid. The lettering solid is its own feature, so it can have its own material or colour.

## Fonts

The glyph outlines of the four fonts (all SIL Open Font License, licences in `Resources/fonts`) are embedded as `Resources/fonts/outlines.json`,
generated from the `.ttf` files by `tools/generate_font_outlines.py`. Lettering reads these outlines directly (no operating-system font code runs),
so geometry is identical on every machine. Printable ASCII and Latin-1 are included where the font has them; any other character is reported by
name. Kerning is not applied.

## Limits and known costs

- Raised and inlay text must lie wholly on its face; text that hangs over the edge is refused with a message.
- The inlay inset runs on a finely faceted copy of the outlines (3 chords per curved segment), so the lettering solid is slightly polygonal.
  In a Debug build an inlay takes about 6 to 8 seconds to regenerate (about 3 to 4 seconds of that is the Boolean cut, the same as engraving,
  the rest the inset); Release builds are far faster. A safer or faster inset would need a different offset strategy and was left alone.
- Stencil is a stencil font: its letters are connected by bridges so the inside of O, A and B stays attached.

## Verification

- `--cad-text-check`: 79 checks (geometry, editing, inlay Undo/Redo, save/reopen, export, Manufacturing Layout extraction, the Text tool driven
  through the workspace panel). Writes `build/cad-text-check-*.png` renderings.
- `tools/cad_api/text_workflow.py OUTDIR`: drives the running application through its local API and captures PNGs.
