"""Render the walnut restyle candidates and their small-size ladders.

Usage: build.py [--master PNG] [--out DIR] [NAME_PREFIX ...]

With no prefixes every candidate of both rounds is rendered. One-color marks
are written twice, tinted for the dark and for the light theme canvas. The
second round (11 to 20) is written to the round-2 folder.
"""
from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path
from collections.abc import Callable

import numpy as np

import common as c
import flat
import pencil
import prints
from curves import anatomy
from shapes import MasterError, load_layers

STUDY_DIR = Path(__file__).resolve().parent.parent
REPOSITORY = STUDY_DIR.parents[2]
# The illustration every candidate is traced from: the mark that shipped when the study began.
DEFAULT_MASTER = Path(__file__).resolve().parent / "traced-walnut.png"
FONTS_DIR = REPOSITORY / "packaging" / "fonts"

# Inks for the one-color marks, by theme canvas.
IVORY, GRAPHITE = "#efe4da", "#403b40"
PAPER = "#f1e9dc"
TAN, UMBER = "#d9bb91", "#6b4a31"
LINE_ON_DARK, LINE_ON_LIGHT = "#f7eee8", "#322832"
PRINT_ON_DARK, PRINT_ON_LIGHT = "#f3e8dc", "#33282f"

Maker = Callable[[], np.ndarray]
Table = dict[str, tuple[Maker, ...]]

# The second round keeps the palettes of the marks it grew from.
KERNEL_BASE, KERNEL_SHADE, KERNEL_FOLD = "#d3b285", "#b48d5f", "#4a3526"
SECOND_ROUND_FOLDER = "round-2"


def first_round(layers, lines) -> Table:
    """Each candidate's renderer: one for a full-color mark, (on dark, on light) for a one-color mark."""
    return {
        "01-graphite-study": (
            lambda: pencil.graphite_study(layers, lines, color=IVORY),
            lambda: pencil.graphite_study(layers, lines, color=GRAPHITE)),
        "02-contour-sketch": (
            lambda: pencil.contour_sketch(layers, lines, color=IVORY),
            lambda: pencil.contour_sketch(layers, lines, color=GRAPHITE)),
        "03-colored-pencil": (lambda: pencil.colored_pencil(layers, lines),),
        "04-solid-kernel": (
            lambda: flat.solid_kernel(layers, lines, color=TAN),
            lambda: flat.solid_kernel(layers, lines, color=UMBER)),
        "05-monoline": (
            lambda: flat.monoline(layers, lines, color=LINE_ON_DARK),
            lambda: flat.monoline(layers, lines, color=LINE_ON_LIGHT)),
        "06-two-halves": (
            lambda: flat.two_halves(layers, lines, color=TAN),
            lambda: flat.two_halves(layers, lines, color=UMBER)),
        "07-flat-tones": (
            lambda: flat.flat_tones(layers, lines, base=KERNEL_BASE, shade=KERNEL_SHADE, fold=KERNEL_FOLD),),
        "08-linocut": (
            lambda: prints.linocut(layers, lines, color="#f1e4d3"),
            lambda: prints.linocut(layers, lines, color="#3d2c24")),
        "09-engraving": (
            lambda: prints.engraving(layers, lines, color=PRINT_ON_DARK, scratchboard=True),
            lambda: prints.engraving(layers, lines, color=PRINT_ON_LIGHT)),
        "10-stipple": (
            lambda: prints.stipple(layers, lines, color=PRINT_ON_DARK, scratchboard=True),
            lambda: prints.stipple(layers, lines, color=PRINT_ON_LIGHT)),
    }


def second_round(layers, lines) -> Table:
    """Ten variations on the three marks chosen from the first round: 01, 04 and 07."""
    bold = dict(seam_gap=48.0, mouth=66.0, crease=(1.25, 11.0), swoosh=0.0, corner=10.0)
    folded = dict(seam_gap=30.0, mouth=52.0, crease=(0.9, 6.0), swoosh=11.0, low_swoosh=10.0, corner=4.0)
    return {
        "11-tonal-study": (
            lambda: pencil.tonal_study(layers, lines, color=IVORY, chalk=True),
            lambda: pencil.tonal_study(layers, lines, color=GRAPHITE)),
        "12-graphite-on-paper": (
            lambda: pencil.graphite_on_paper(layers, lines, paper=PAPER, color=GRAPHITE),),
        "13-bold-pencil": (
            lambda: pencil.bold_pencil(layers, lines, color=IVORY),
            lambda: pencil.bold_pencil(layers, lines, color=GRAPHITE)),
        "14-bold-kernel": (
            lambda: flat.solid_kernel(layers, lines, color=TAN, **bold),
            lambda: flat.solid_kernel(layers, lines, color=UMBER, **bold)),
        "15-folded-kernel": (
            lambda: flat.solid_kernel(layers, lines, color=TAN, **folded),
            lambda: flat.solid_kernel(layers, lines, color=UMBER, **folded)),
        "16-two-tones": (
            lambda: flat.two_tones(layers, lines, base=KERNEL_BASE, fold=KERNEL_FOLD),),
        "17-cast-shade": (
            lambda: flat.cast_shade(layers, lines, base=KERNEL_BASE, shade=KERNEL_SHADE, fold=KERNEL_FOLD),),
        "18-kraft": (
            lambda: flat.flat_tones(layers, lines, base="#c4b196", shade="#a08c72", fold="#41362e"),),
        "19-pencil-over-tones": (
            lambda: pencil.pencil_over_tones(layers, lines, base=KERNEL_BASE, shade=KERNEL_SHADE, line=KERNEL_FOLD),),
        "20-shaded-kernel": (
            lambda: pencil.shaded_kernel(layers, lines, color=TAN),
            lambda: pencil.shaded_kernel(layers, lines, color=UMBER)),
    }


def render(name: str, makers: tuple[Maker, ...], folder: Path) -> None:
    suffixes = ("",) if len(makers) == 1 else ("-on-dark", "-on-light")
    for maker, suffix in zip(makers, suffixes, strict=True):
        target = folder / f"{name}{suffix}.png"
        c.save_master(maker(), target)
        c.save_ladder(target, folder / "ladders" / target.name)
        c.save_reduced(target, folder / "tiles" / target.name, c.TILE_SIZE)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--master", type=Path, default=DEFAULT_MASTER)
    parser.add_argument("--out", type=Path, default=STUDY_DIR)
    parser.add_argument("names", nargs="*", help="render only candidates whose name starts with one of these")
    arguments = parser.parse_args()

    try:
        layers = load_layers(str(arguments.master))
    except MasterError as error:
        print(error, file=sys.stderr)
        return 1
    lines = anatomy(layers)
    folders = {name: arguments.out for name in first_round(layers, lines)}
    folders |= {name: arguments.out / SECOND_ROUND_FOLDER for name in second_round(layers, lines)}
    table = first_round(layers, lines) | second_round(layers, lines)
    assert len(table) == len(folders), "a candidate name is used in both rounds"
    chosen = [name for name in table if not arguments.names or name.startswith(tuple(arguments.names))]
    if not chosen:
        print(f"NO_CANDIDATE: nothing matches {arguments.names}; candidates are {', '.join(table)}.", file=sys.stderr)
        return 1

    try:
        c.save_board_fonts(FONTS_DIR, arguments.out / "fonts.css")
    except FileNotFoundError as error:
        print(error, file=sys.stderr)
        return 1
    c.save_reduced(arguments.master, arguments.out / "00-current.png", c.MASTER_SIZE // 2)
    c.save_ladder(arguments.master, arguments.out / "ladders" / "00-current.png")
    c.save_reduced(arguments.master, arguments.out / "tiles" / "00-current.png", c.TILE_SIZE)
    for name in chosen:
        started = time.monotonic()
        render(name, table[name], folders[name])
        print(f"{name}: {time.monotonic() - started:.1f}s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
