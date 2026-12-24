# BetterFlash walnut marks

The sole walnut is the primary app identity: a flat drawing in two tones, the
kernel (`#d3b285`) and its folds (`#4a3526`), with no outline, rim, shading or
highlights. Keep its colors in both themes; it is a brand mark, not a state
indicator or action glyph.

The blueberry and spinach pairings are bundled for selective future use. They
are in the illustrated style the walnut had before and do not match it.

## Reserved tea studies

The ceramic, glass, and porcelain teacup variants are retained design candidates
under `tea-studies/`, together with their generation prompts. Their current use
is limited to the isolated logo comparison gallery. Incorporating them into app
branding or content awaits an explicit user choice. The walnut is the selected
primary logo.

## App assets

| Asset | Purpose | QML variant |
| --- | --- | --- |
| `walnut.png` | Primary header, window and launcher mark | `walnut` (default) |
| `walnut-blueberry.png` | Reserved alternate mark | `walnut-blueberry` |
| `walnut-spinach.png` | Reserved alternate mark | `walnut-spinach` |

All masters are square 1254px PNGs with alpha transparency and built-in padding.
The reusable `BrandMark` component preserves their proportions and decodes to the
display size at the screen's pixel ratio. For example:

```qml
BrandMark { variant: "walnut-blueberry" }
```

`walnut.png` is drawn by script, with no image model. It is candidate 16 of
the restyle study, `docs/design/walnut-restyle/round-2/16-two-tones.png`: the
study's generator traces the illustrated walnut and redraws its silhouette and
folds. To change the mark, change the generator, rebuild the candidate, copy it
here and export the icons again. See `docs/design/walnut-restyle/README.md`.

The two pairings and the illustrated walnut were extracted from the approved
presentation boards under `docs/design/food-logos/` with the built-in image
generation tool; `prompts.json` records the prompts and reference paths. The
illustrated walnut is kept as
`docs/design/walnut-restyle/generate/traced-walnut.png`.

Run `scripts/export-brand-icons.sh` with ImageMagick installed to reproduce the
committed desktop sizes (16, 24, 32, 48, 64, 128, 256, 512px) and Android density
icons (48, 72, 96, 144, 192px). ImageMagick is an asset maintenance dependency,
not a build or application dependency. Normal builds consume committed PNGs.

Android packaging is a draft pending a build with an Android Qt kit and device
verification. Its launcher uses the same sole walnut master.
