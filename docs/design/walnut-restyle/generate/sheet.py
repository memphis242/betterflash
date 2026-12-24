"""Contact sheet of chosen marks for side-by-side review: each mark on the dark and the light theme
canvas, large and at its real display sizes.

    python3 sheet.py <out.png> <name prefix>[:<note>]...      e.g. sheet.py /tmp/pencil.png 11 "13:from 01" 01
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

import cairo
import cv2
import numpy as np

import common as c

STUDY_DIR = Path(__file__).resolve().parent.parent
Tone = tuple[float, float, float]


def tone(value: str) -> Tone:
    red, green, blue = c.hex_color(value)
    return red / 255.0, green / 255.0, blue / 255.0


DARK_CANVAS, LIGHT_CANVAS = tone("#211722"), tone("#eee9e0")
INK, MUTED, RULE = tone("#f7eee8"), tone("#c9b7c0"), tone("#594454")
LABEL_HEIGHT, LADDER_HEIGHT, LADDER_GAP, RULE_WIDTH = 44, 112, 10, 2


def find(prefix: str) -> tuple[str, Path, Path]:
    """The label of the one mark whose files start with `prefix`, and its dark and light masters."""
    found = sorted(path for pattern in ("*.png", "round-*/*.png") for path in STUDY_DIR.glob(pattern)
                   if path.name.startswith(prefix))
    names = sorted({path.stem.removesuffix("-on-dark").removesuffix("-on-light") for path in found})
    if len(names) != 1:
        sys.exit(f"{prefix!r} should name one mark, but matches {', '.join(names) or 'none'}")
    dark = next((path for path in found if path.stem.endswith("-on-dark")), found[0])
    light = next((path for path in found if path.stem.endswith("-on-light")), found[0])
    number, _, name = names[0].partition("-")
    return f"{number} {name.replace('-', ' ')}", dark, light


def load(path: Path) -> np.ndarray:
    """A master as premultiplied RGBA floats."""
    image = cv2.imread(str(path), cv2.IMREAD_UNCHANGED)
    if image is None or image.ndim != 3 or image.shape[2] != 4:
        sys.exit(f"{path} is not a readable RGBA image")
    rgba = cv2.cvtColor(image, cv2.COLOR_BGRA2RGBA).astype(np.float32) / 255.0
    rgba[..., :3] *= rgba[..., 3:4]
    return rgba


def on_canvas(mark: np.ndarray, canvas: Tone, size: int) -> np.ndarray:
    small = cv2.resize(mark, (size, size), interpolation=cv2.INTER_AREA)
    return small[..., :3] + np.float32(canvas) * (1.0 - small[..., 3:4])


def label_band(width: int, title: str, note: str) -> np.ndarray:
    surface = cairo.ImageSurface(cairo.FORMAT_RGB24, width, LABEL_HEIGHT)
    context = cairo.Context(surface)
    context.set_source_rgb(*DARK_CANVAS)
    context.paint()
    context.select_font_face("monospace", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD)
    context.set_font_size(18)
    context.set_source_rgb(*INK)
    context.move_to(14, 29)
    context.show_text(title)
    context.select_font_face("monospace", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_NORMAL)
    context.set_font_size(13)
    context.set_source_rgb(*MUTED)
    context.move_to(width - 14 - context.text_extents(note).x_advance, 29)
    context.show_text(note)
    surface.flush()
    pixels = np.frombuffer(surface.get_data(), np.uint8).reshape(LABEL_HEIGHT, surface.get_stride() // 4, 4)
    return pixels[:, :width, 2::-1].astype(np.float32) / 255.0


def cell(spec: str, size: int) -> np.ndarray:
    prefix, _, note = spec.partition(":")
    title, dark, light = find(prefix)
    rows = [label_band(size, title, note)]
    for path, canvas in ((dark, DARK_CANVAS), (light, LIGHT_CANVAS)):
        mark = load(path)
        ladder = np.ones((LADDER_HEIGHT, size, 3), np.float32) * np.float32(canvas)
        left = LADDER_GAP
        for pixels in c.LADDER_SIZES:
            top = (LADDER_HEIGHT - pixels) // 2
            ladder[top:top + pixels, left:left + pixels] = on_canvas(mark, canvas, pixels)
            left += pixels + LADDER_GAP
        assert left <= size, "the ladder fits the cell"
        rows += [on_canvas(mark, canvas, size), ladder]
    return np.vstack(rows)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("out", type=Path)
    parser.add_argument("marks", nargs="+", metavar="prefix[:note]")
    parser.add_argument("--size", type=int, default=440, help="width of one mark, in px")
    arguments = parser.parse_args()
    ladder_width = sum(c.LADDER_SIZES) + LADDER_GAP * (len(c.LADDER_SIZES) + 1)
    if arguments.size < ladder_width:
        parser.error(f"--size must be at least {ladder_width} to hold the real-size row")

    cells = [cell(spec, arguments.size) for spec in arguments.marks]
    rule = np.ones((cells[0].shape[0], RULE_WIDTH, 3), np.float32) * np.float32(RULE)
    sheet = cells[0]
    for extra in cells[1:]:
        sheet = np.hstack([sheet, rule, extra])
    arguments.out.parent.mkdir(parents=True, exist_ok=True)
    pixels = (sheet.clip(0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)
    if not cv2.imwrite(str(arguments.out), cv2.cvtColor(pixels, cv2.COLOR_RGB2BGR)):
        sys.exit(f"could not write {arguments.out}")
    print(f"{arguments.out}: {sheet.shape[1]} x {sheet.shape[0]}")


if __name__ == "__main__":
    main()
