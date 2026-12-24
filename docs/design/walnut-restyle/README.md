# Walnut restyle study

Ten candidate treatments of the BetterFlash walnut. The shipped mark reads as
machine-generated: an ivory sticker rim, airbrushed highlights and a saturated
gold. Each candidate keeps the same walnut drawing and changes only how it is
rendered.

These are candidates awaiting a choice. None is wired into the app; the assets
under `packaging/branding/` and the exported launcher icons are unchanged.

## Viewing

Open `index.html` in a browser. It shows every candidate beside the current
mark on the dark and the light theme canvas, at the real display sizes (96 to
16 px), and in a mock of the app header. Tick the candidates to take further,
add notes, and hand the shortlist back with the button at the top right.

## Candidates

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

One-color marks come in two files, tinted for the dark and for the light theme
canvas. For the engraving and the stipple the two files are different drawings:
on the dark canvas the lines and dots carry the light instead of the shadow.
Full-color marks are a single file. All masters are square 1254 px PNGs with
alpha transparency and the same padding as `packaging/branding/walnut.png`.

`ladders/` holds each mark at 96, 64, 48, 32, 24 and 16 px on one transparent
strip, rendered at twice those sizes for high-density screens. `00-current.png`
is a reduced copy of the shipped mark for comparison. `fonts.css` carries
the two IBM Plex Mono weights from `packaging/fonts/` as inline data, so the
board renders in the app's typeface even when a review tool serves it from a
sandboxed origin; the license is `packaging/licenses/IBM-Plex-Mono-OFL.txt`.

## How they are made

No image model is involved. `generate/` reads `packaging/branding/walnut.png`
and separates it by tone into the silhouette, the outline, the folds, the form
shading and the highlights, then finds the centerlines of the folds. Each
candidate is drawn from those shapes:

- `flat.py` fills and cuts the shapes directly.
- `pencil.py` lays strokes down as pressure, each with a landing, a lift-off
  and a slight drift, then develops the pressure against a paper-tooth texture
  so that light strokes break up the way graphite does.
- `prints.py` carves a relief block, modulates engraved line thickness by
  tone, and spaces stipple dots by weighted relaxation.

Random seeds are fixed, so a rebuild reproduces the committed files.

## Rebuilding

```sh
python3 docs/design/walnut-restyle/generate/build.py            # all ten
python3 docs/design/walnut-restyle/generate/build.py 02 05      # by name prefix
```

The generator needs Python 3 with `numpy`, `scipy`, `opencv-python` and
`pycairo`. These are asset maintenance dependencies, not build or application
dependencies.
