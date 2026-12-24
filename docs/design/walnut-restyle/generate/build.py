"""Render the walnut restyle candidates and their small-size ladders.

Usage: build.py [--master PNG] [--out DIR] [NAME_PREFIX ...]

With no prefixes every candidate is rendered. One-color marks are written
twice, tinted for the dark and for the light theme canvas.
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
DEFAULT_MASTER = REPOSITORY / "packaging" / "branding" / "walnut.png"
FONTS_DIR = REPOSITORY / "packaging" / "fonts"

# Inks for the one-color marks, by theme canvas.
IVORY, GRAPHITE = "#efe4da", "#403b40"
TAN, UMBER = "#d9bb91", "#6b4a31"
LINE_ON_DARK, LINE_ON_LIGHT = "#f7eee8", "#322832"
PRINT_ON_DARK, PRINT_ON_LIGHT = "#f3e8dc", "#33282f"

Maker = Callable[[], np.ndarray]


def candidates(layers, lines) -> dict[str, tuple[Maker, ...]]:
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
            lambda: flat.flat_tones(layers, lines, base="#d3b285", shade="#b48d5f", fold="#4a3526"),),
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
    table = candidates(layers, anatomy(layers))
    chosen = [name for name in table if not arguments.names or name.startswith(tuple(arguments.names))]
    if not chosen:
        print(f"NO_CANDIDATE: nothing matches {arguments.names}; candidates are {', '.join(table)}.", file=sys.stderr)
        return 1

    try:
        c.save_board_fonts(FONTS_DIR, arguments.out / "fonts.css")
    except FileNotFoundError as error:
        print(error, file=sys.stderr)
        return 1
    c.save_reference(arguments.master, arguments.out / "00-current.png")
    c.save_ladder(arguments.master, arguments.out / "ladders" / "00-current.png")
    for name in chosen:
        started = time.monotonic()
        makers = table[name]
        suffixes = ("",) if len(makers) == 1 else ("-on-dark", "-on-light")
        for maker, suffix in zip(makers, suffixes, strict=True):
            target = arguments.out / f"{name}{suffix}.png"
            c.save_master(maker(), target)
            c.save_ladder(target, arguments.out / "ladders" / target.name)
        print(f"{name}: {time.monotonic() - started:.1f}s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
