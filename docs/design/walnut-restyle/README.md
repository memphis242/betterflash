# Walnut restyle study

Candidate treatments of the BetterFlash walnut. The illustrated mark the app
shipped with read as machine-generated: an ivory sticker rim, airbrushed
highlights and a saturated gold. Each candidate keeps the same walnut drawing
and changes only how it is rendered.

## Outcome

16 Two tones was adopted on 2026-12-24. `packaging/branding/walnut.png` is a
copy of `round-2/16-two-tones.png`, and the launcher icons are exported from
it. Where this study says "current mark" it means the illustrated one it
started from, kept as `generate/traced-walnut.png` and shown as `00-current`.

## Viewing

Open `index.html` in a browser. It has one tab per round. Every mark is shown
on the dark and the light theme canvas, at the real display sizes (96 to
16 px), and in a mock of the app header. In the open round, tick the marks to
take further, add notes, and hand the shortlist back with the button at the
top right.

For chosen marks side by side in one PNG, on both canvases and at the real
sizes, name them by file name prefix, each with an optional note:

```sh
python3 docs/design/walnut-restyle/generate/sheet.py /tmp/sheet.png 11 "13:from 01" 01
```

## Round 1

Ten treatments in four families. 01, 04 and 07 went forward.

| ID | Files | Family | Treatment |
| --- | --- | --- | --- |
| 01 | `01-graphite-study-on-{dark,light}.png` | pencil | Searched contour, dark folds, diagonal hatching over the shaded areas |
| 02 | `02-contour-sketch-on-{dark,light}.png` | pencil | Contour gone over twice, folds pressed in, no shading |
| 03 | `03-colored-pencil.png` | pencil | Ochre ground, sienna shading, umber folds and contour |
| 04 | `04-solid-kernel-on-{dark,light}.png` | simple | One flat tone with the seam, creases and upper curves cut out |
| 05 | `05-monoline-on-{dark,light}.png` | simple | One even line weight |
| 06 | `06-two-halves-on-{dark,light}.png` | simple | Silhouette and seam only |
| 07 | `07-flat-tones.png` | flat | The present drawing without rim, outline or highlights, in a muted palette |
| 08 | `08-linocut-on-{dark,light}.png` | print | One-block relief print with a hand-cut edge |
| 09 | `09-engraving-on-{dark,light}.png` | print | Swelling parallel lines that bend over each lobe |
| 10 | `10-stipple-on-{dark,light}.png` | print | Pen dots spaced by tone |

## Round 2

Ten variations on the three marks picked in round 1, in `round-2/`.

| ID | Files | From | What changed |
| --- | --- | --- | --- |
| 11 | `11-tonal-study-on-{dark,light}.png` | 01 | The whole kernel carries tone; the dark canvas gets its own chalk drawing of the lit ridges |
| 12 | `12-graphite-on-paper.png` | 01 | The round 1 drawing on a kernel-shaped piece of ivory paper, one file for both themes |
| 13 | `13-bold-pencil-on-{dark,light}.png` | 01 | Blunt soft pencil: heavier contour, one stroke per fold, coarser hatching |
| 14 | `14-bold-kernel-on-{dark,light}.png` | 04 | Seam and two creases only, cut wider, corners eased |
| 15 | `15-folded-kernel-on-{dark,light}.png` | 04 | Finer cuts and two more folds |
| 16 | `16-two-tones.png` | 07 | Kernel and folds only, no form shading |
| 17 | `17-cast-shade.png` | 07 | Shading redrawn as one shadow falling away from the upper left |
| 18 | `18-kraft.png` | 07 | The same drawing in a greyer, paper-like palette |
| 19 | `19-pencil-over-tones.png` | 01 and 07 | Flat kernel and shading with the contour and folds drawn over them in pencil |
| 20 | `20-shaded-kernel-on-{dark,light}.png` | 01 and 04 | The solid kernel's shape filled in with pencil hatching |

## Files

One-color marks come in two files, tinted for the dark and for the light theme
canvas. For 09, 10 and 11 the two files are different drawings: on the dark
canvas the marks carry the light instead of the shadow. Full-color marks are a
single file. All masters are square 1254 px PNGs with alpha transparency, the
kernel placed where it sits in the illustrated walnut.

Beside the masters of each round:

- `ladders/` holds each mark at 96, 64, 48, 32, 24 and 16 px on one
  transparent strip, rendered at twice those sizes for high-density screens.
- `tiles/` holds each mark at 448 px for the board's grid. A page holding
  every full-size master at once is heavy enough to fail on a machine that is
  short of memory.

`00-current.png` is a reduced copy of the illustrated walnut for comparison.
`fonts.css` carries the two IBM Plex Mono weights from `packaging/fonts/` as
inline data, so the board renders in the app's typeface even when a review
tool serves it from a sandboxed origin; the license is
`packaging/licenses/IBM-Plex-Mono-OFL.txt`.

## How they are made

No image model is involved. `generate/` reads the illustrated walnut,
`generate/traced-walnut.png`, and separates it by tone into the silhouette, the outline, the folds, the form
shading and the highlights, then finds the centerlines of the folds. Each
candidate is drawn from those shapes:

- `flat.py` fills and cuts the shapes directly.
- `pencil.py` lays strokes down as pressure, each with a landing, a lift-off
  and a slight drift, then develops the pressure against a paper-tooth texture
  so that light strokes break up the way graphite does. The two crosses of
  round 2 draw those strokes over the flat shapes.
- `prints.py` carves a relief block, modulates engraved line thickness by
  tone, and spaces stipple dots by weighted relaxation.

Random seeds are fixed, so a rebuild reproduces the committed files.

## Rebuilding

```sh
python3 docs/design/walnut-restyle/generate/build.py            # both rounds
python3 docs/design/walnut-restyle/generate/build.py 02 15      # by name prefix
```

The generator needs Python 3 with `numpy`, `scipy`, `opencv-python` and
`pycairo`. These are asset maintenance dependencies, not build or application
dependencies.
