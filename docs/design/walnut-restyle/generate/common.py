"""Shared drawing, compositing and preview helpers for the walnut restyle study."""
from __future__ import annotations

import base64
from pathlib import Path
from collections.abc import Iterable, Sequence

import cairo
import cv2
import numpy as np

from shapes import MASTER_SIZE

SUPERSAMPLE = 2
WORK_SIZE = MASTER_SIZE * SUPERSAMPLE

Color = tuple[int, int, int]


def hex_color(value: str) -> Color:
    value = value.lstrip("#")
    assert len(value) == 6, value
    return (int(value[0:2], 16), int(value[2:4], 16), int(value[4:6], 16))


def new_mask_surface() -> tuple[cairo.ImageSurface, cairo.Context]:
    """An 8-bit coverage surface addressed in master coordinates."""
    surface = cairo.ImageSurface(cairo.FORMAT_A8, WORK_SIZE, WORK_SIZE)
    context = cairo.Context(surface)
    context.scale(SUPERSAMPLE, SUPERSAMPLE)
    context.set_line_join(cairo.LINE_JOIN_ROUND)
    context.set_line_cap(cairo.LINE_CAP_ROUND)
    return surface, context


def mask_array(surface: cairo.ImageSurface) -> np.ndarray:
    """Coverage of an A8 surface as float32 0..1 at working resolution."""
    surface.flush()
    stride = surface.get_stride()
    data = np.frombuffer(surface.get_data(), np.uint8).reshape(WORK_SIZE, stride)
    return data[:, :WORK_SIZE].astype(np.float32) / 255.0


def trace_loops(context: cairo.Context, loops: Iterable[np.ndarray], *, closed: bool = True) -> None:
    for loop in loops:
        context.move_to(*loop[0])
        for x, y in loop[1:]:
            context.line_to(x, y)
        if closed:
            context.close_path()


def fill_mask(loops: Sequence[np.ndarray]) -> np.ndarray:
    surface, context = new_mask_surface()
    context.set_fill_rule(cairo.FILL_RULE_EVEN_ODD)
    trace_loops(context, loops)
    context.fill()
    return mask_array(surface)


def stroke_mask(paths: Sequence[np.ndarray], width: float, *, closed: bool) -> np.ndarray:
    surface, context = new_mask_surface()
    context.set_line_width(width)
    trace_loops(context, paths, closed=closed)
    context.stroke()
    return mask_array(surface)


def upscale(mask: np.ndarray) -> np.ndarray:
    """A master-resolution soft mask at working resolution."""
    assert mask.shape == (MASTER_SIZE, MASTER_SIZE), mask.shape
    return cv2.resize(mask, (WORK_SIZE, WORK_SIZE), interpolation=cv2.INTER_CUBIC).clip(0.0, 1.0)


def layer(coverage: np.ndarray, color: Color) -> np.ndarray:
    """A straight-alpha float RGBA layer of one flat color."""
    rgba = np.empty(coverage.shape + (4,), np.float32)
    rgba[..., :3] = np.float32(color) / 255.0
    rgba[..., 3] = coverage
    return rgba


def over(top: np.ndarray, bottom: np.ndarray) -> np.ndarray:
    """Straight-alpha 'over' compositing of float RGBA layers."""
    top_a = top[..., 3:4]
    bottom_a = bottom[..., 3:4]
    out_a = top_a + bottom_a * (1.0 - top_a)
    safe = np.where(out_a > 1e-6, out_a, 1.0)
    rgb = (top[..., :3] * top_a + bottom[..., :3] * bottom_a * (1.0 - top_a)) / safe
    return np.concatenate([rgb, out_a], axis=-1)


def stack(layers: Sequence[np.ndarray]) -> np.ndarray:
    """Composite layers given bottom-first."""
    assert layers, "nothing to composite"
    result = layers[0]
    for upper in layers[1:]:
        result = over(upper, result)
    return result


def save_master(rgba: np.ndarray, path: Path) -> None:
    """Write a float RGBA working-resolution image as a master-size PNG."""
    assert rgba.shape == (WORK_SIZE, WORK_SIZE, 4), rgba.shape
    premultiplied = rgba.copy()
    premultiplied[..., :3] *= premultiplied[..., 3:4]
    small = cv2.resize(premultiplied, (MASTER_SIZE, MASTER_SIZE), interpolation=cv2.INTER_AREA)
    alpha = small[..., 3:4]
    small[..., :3] = np.where(alpha > 1e-6, small[..., :3] / np.where(alpha > 1e-6, alpha, 1.0), 0.0)
    out = (small.clip(0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)
    path.parent.mkdir(parents=True, exist_ok=True)
    ok = cv2.imwrite(str(path), cv2.cvtColor(out, cv2.COLOR_RGBA2BGRA))
    assert ok, f"could not write {path}"


TILE_SIZE = 448  # the board's grid shows a mark at up to 224 px; twice that for high-density screens


def save_reduced(master_png: Path, path: Path, size: int) -> None:
    """A square master reduced to `size` pixels.

    The board's grid uses reduced copies: a page holding every full-size master
    at once is heavy enough to fail on a machine that is short of memory.
    """
    image = cv2.imread(str(master_png), cv2.IMREAD_UNCHANGED)
    assert image is not None and image.ndim == 3 and image.shape[2] == 4, master_png
    rgba = image.astype(np.float32) / 255.0
    rgba[..., :3] *= rgba[..., 3:4]
    small = cv2.resize(rgba, (size, size), interpolation=cv2.INTER_AREA)
    alpha = small[..., 3:4]
    small[..., :3] = np.where(alpha > 1e-6, small[..., :3] / np.where(alpha > 1e-6, alpha, 1.0), 0.0)
    path.parent.mkdir(parents=True, exist_ok=True)
    ok = cv2.imwrite(str(path), (small.clip(0.0, 1.0) * 255.0 + 0.5).astype(np.uint8))
    assert ok, f"could not write {path}"


BOARD_FONT_WEIGHTS = (("IBMPlexMono-Regular.ttf", 400), ("IBMPlexMono-Bold.ttf", 700))


def save_board_fonts(fonts_dir: Path, path: Path) -> None:
    """The app typeface as a stylesheet with the font data inline.

    A review host may serve the board from a sandboxed origin, where a font
    fetched by URL is refused; inline data loads everywhere.
    """
    rules = []
    for file_name, weight in BOARD_FONT_WEIGHTS:
        source = fonts_dir / file_name
        if not source.is_file():
            raise FileNotFoundError(f"BOARD_FONT_MISSING: {source} is needed to write {path.name}.")
        encoded = base64.b64encode(source.read_bytes()).decode("ascii")
        rules.append(
            f'@font-face {{ font-family: "Board Mono"; font-weight: {weight}; '
            f'src: url("data:font/ttf;base64,{encoded}") format("truetype"); }}')
    path.write_text("/* Generated by generate/build.py from packaging/fonts. */\n" + "\n".join(rules) + "\n",
                    encoding="ascii")


LADDER_SIZES = (96, 64, 48, 32, 24, 16)
LADDER_GAP = 12
LADDER_SCALE = 2  # rendered for a 2x display; the board shows it at half size


def ladder_offsets() -> tuple[int, ...]:
    """Left edge of each size slot in the ladder, in logical pixels."""
    offsets = []
    x = 0
    for size in LADDER_SIZES:
        offsets.append(x)
        x += size + LADDER_GAP
    return tuple(offsets)


def save_ladder(master_png: Path, path: Path) -> None:
    """The mark at its real display sizes, side by side on a transparent strip.

    Each size is reduced from the master with an area filter, which is how the
    app and the launcher icons arrive at their small renderings.
    """
    image = cv2.imread(str(master_png), cv2.IMREAD_UNCHANGED)
    assert image is not None and image.ndim == 3 and image.shape[2] == 4, master_png
    rgba = image.astype(np.float32) / 255.0
    rgba[..., :3] *= rgba[..., 3:4]
    height = LADDER_SIZES[0] * LADDER_SCALE
    width = (ladder_offsets()[-1] + LADDER_SIZES[-1]) * LADDER_SCALE
    strip = np.zeros((height, width, 4), np.float32)
    for size, offset in zip(LADDER_SIZES, ladder_offsets(), strict=True):
        pixels = size * LADDER_SCALE
        small = cv2.resize(rgba, (pixels, pixels), interpolation=cv2.INTER_AREA)
        top = (height - pixels) // 2
        left = offset * LADDER_SCALE
        strip[top:top + pixels, left:left + pixels] = small
    alpha = strip[..., 3:4]
    strip[..., :3] = np.where(alpha > 1e-6, strip[..., :3] / np.where(alpha > 1e-6, alpha, 1.0), 0.0)
    out = (strip.clip(0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)
    path.parent.mkdir(parents=True, exist_ok=True)
    ok = cv2.imwrite(str(path), out)
    assert ok, f"could not write {path}"
