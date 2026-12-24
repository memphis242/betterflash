"""Pencil renderings: strokes laid down as pressure, then caught by paper tooth.

The drawing is modelled the way a small soft-pencil sketch behaves when
enlarged: every line is one or more separate strokes with a landing, a lift-off
and a slight drift; graphite only reaches the paper's peaks unless pressed hard.
"""
from __future__ import annotations


import cairo
import cv2
import numpy as np
from scipy import ndimage as ndi
from scipy.special import erf

import common as c
from curves import Anatomy, Spine, calm, lit_side, normals, ribbon
from flat import fold_fill, kernel_mask, shade_fill
from shapes import MASTER_SIZE, Layers, contours, resample


def paper_tooth(rng: np.random.Generator, *, fine: float = 0.9, coarse: float = 2.6) -> np.ndarray:
    """Paper roughness in 0..1 (uniformly distributed) at working resolution."""
    def band(sigma_master: float) -> np.ndarray:
        noise = rng.standard_normal((c.WORK_SIZE, c.WORK_SIZE)).astype(np.float32)
        blurred = cv2.GaussianBlur(noise, (0, 0), sigma_master * c.SUPERSAMPLE)
        return blurred / blurred.std()

    mixed = band(fine) + 0.75 * band(coarse)
    mixed /= mixed.std()
    return (0.5 * (1.0 + erf(mixed / np.sqrt(2.0)))).astype(np.float32)


def smooth_noise(rng: np.random.Generator, count: int, wavelength: float) -> np.ndarray:
    """Unit-variance noise along a line of `count` samples, varying over `wavelength` samples."""
    raw = rng.standard_normal(count + int(6 * wavelength))
    smooth = ndi.gaussian_filter1d(raw, max(wavelength / 2.5, 1.0))[int(3 * wavelength):int(3 * wavelength) + count]
    return smooth / max(smooth.std(), 1e-6) if count > 4 else np.zeros(count)


class Sheet:
    """Accumulates pencil pressure for one pigment and develops it against the paper."""

    def __init__(self, rng: np.random.Generator) -> None:
        self.rng = rng
        self.surface, self.context = c.new_mask_surface()

    def stroke(self, points: np.ndarray, *, width: float | np.ndarray, pressure: float,
               landing: float = 0.45, lift: float = 0.12, slim: float = 0.5) -> None:
        """One pencil stroke: a ribbon that lands, travels and lifts off.

        `width` is the full line width, either one value or one per point.
        """
        if len(points) < 3:
            return
        count = len(points)
        along = np.linspace(0.0, 1.0, count)
        # Narrower at both ends, with a little breathing along the way.
        ends = np.minimum(np.minimum(along / 0.12, (1.0 - along) / 0.22), 1.0)
        profile = slim + (1.0 - slim) * np.sin(ends * np.pi / 2)
        breathing = 1.0 + 0.10 * smooth_noise(self.rng, count, max(count / 3.0, 2.0))
        outline = ribbon(points, 0.5 * np.broadcast_to(width, (count,)) * profile * breathing, cap_steps=6)

        start, end = points[0], points[-1]
        chord = float(np.hypot(*(end - start)))
        path_length = float(np.hypot(*np.diff(points, axis=0).T).sum())
        context = self.context
        if chord > 0.6 * path_length and chord > 4.0:
            gradient = cairo.LinearGradient(start[0], start[1], end[0], end[1])
            gradient.add_color_stop_rgba(0.00, 0, 0, 0, pressure * landing)
            gradient.add_color_stop_rgba(0.07, 0, 0, 0, pressure)
            gradient.add_color_stop_rgba(0.62, 0, 0, 0, pressure * 0.92)
            gradient.add_color_stop_rgba(1.00, 0, 0, 0, pressure * lift)
            context.set_source(gradient)
        else:
            context.set_source_rgba(0, 0, 0, pressure * 0.9)
        context.set_fill_rule(cairo.FILL_RULE_WINDING)
        c.trace_loops(context, [outline])
        context.fill()

    def develop(self, tooth: np.ndarray, *, soften: float = 0.8, grain: float = 0.11,
                body: float = 0.5) -> np.ndarray:
        """Pigment coverage (0..1) left on the paper by the accumulated pressure."""
        pressure = cv2.GaussianBlur(c.mask_array(self.surface), (0, 0), soften * c.SUPERSAMPLE)
        # No pressure leaves no mark; full pressure fills even the deepest valleys.
        caught = np.clip((pressure * (1.0 + 2.0 * grain) - tooth) / (2.0 * grain), 0.0, 1.0)
        caught = caught * caught * (3.0 - 2.0 * caught)
        return caught * (body + (1.0 - body) * np.clip(pressure, 0.0, 1.0))


def drift(points: np.ndarray, rng: np.random.Generator, *, amplitude: float, wavelength: float,
          spacing: float, closed: bool) -> np.ndarray:
    """The line as a hand would repeat it: same route, slightly off."""
    count = len(points)
    samples = max(wavelength / spacing, 2.0)
    if closed:
        raw = rng.standard_normal(count)
        offset = ndi.gaussian_filter1d(raw, samples / 2.5, mode="wrap")
        offset /= max(offset.std(), 1e-6)
        tangent = np.roll(points, -1, axis=0) - np.roll(points, 1, axis=0)
        tangent /= np.maximum(np.hypot(tangent[:, 0], tangent[:, 1]), 1e-9)[:, None]
        normal = np.column_stack([-tangent[:, 1], tangent[:, 0]])
    else:
        offset = smooth_noise(rng, count, samples)
        normal = normals(points)
    return points + normal * (offset * amplitude)[:, None]


def split_strokes(points: np.ndarray, rng: np.random.Generator, *, spacing: float,
                  lengths: tuple[float, float], max_turn: float = 1.7,
                  overlap: tuple[float, float] = (10.0, 34.0), closed: bool = True) -> list[np.ndarray]:
    """Break a long line into the separate strokes a hand would draw it in."""
    count = len(points)
    tangent = np.diff(np.vstack([points, points[:1]]) if closed else points, axis=0)
    heading = np.unwrap(np.arctan2(tangent[:, 1], tangent[:, 0]))
    turning = np.abs(np.diff(heading, append=heading[-1]))
    strokes: list[np.ndarray] = []
    start = int(rng.integers(0, count)) if closed else 0
    covered = 0
    position = start
    total = count if closed else count - 1
    while covered < total:
        target = rng.uniform(*lengths) / spacing
        turned = 0.0
        steps = 0
        while steps < target and turned < max_turn and covered + steps < total:
            turned += turning[(position + steps) % len(turning)]
            steps += 1
        steps = max(steps, 4)
        back = int(rng.uniform(*overlap) / spacing) if strokes else 0
        indices = np.arange(position - back, position + steps + 1)
        indices = indices % count if closed else indices.clip(0, count - 1)
        strokes.append(points[indices])
        position += steps
        covered += steps
    return strokes


def hatch(mask: np.ndarray, rng: np.random.Generator, *, angle_deg: float, spacing: float,
          max_length: tuple[float, float] = (90.0, 190.0), min_length: float = 14.0,
          overshoot: tuple[float, float] = (-4.0, 9.0), bow: float = 2.5,
          angle_jitter: float = 2.5) -> list[np.ndarray]:
    """Parallel hatching strokes covering a master-resolution mask."""
    theta = np.deg2rad(angle_deg)
    direction = np.float64([np.cos(theta), np.sin(theta)])
    normal = np.float64([-direction[1], direction[0]])
    centre = np.float64([MASTER_SIZE / 2, MASTER_SIZE / 2])
    half = MASTER_SIZE * 0.75
    step = 2.0
    travel = np.arange(-half, half, step)
    strokes: list[np.ndarray] = []
    offset = -half
    while offset < half:
        offset += spacing * (1.0 + rng.normal(0.0, 0.14))
        line = centre + normal * offset + direction[None, :] * travel[:, None]
        inside = ndi.map_coordinates(mask, [line[:, 1], line[:, 0]], order=1, mode="constant") > 0.5
        edges = np.flatnonzero(np.diff(np.concatenate([[False], inside, [False]]).astype(np.int8)))
        for first, last in zip(edges[::2], edges[1::2], strict=True):
            run_start, run_end = travel[first], travel[min(last, len(travel) - 1)]
            if run_end - run_start < min_length:
                continue
            cursor = run_start + rng.uniform(*overshoot) * -1.0
            limit = run_end + rng.uniform(*overshoot)
            while cursor < limit - min_length * 0.5:
                reach = min(cursor + rng.uniform(*max_length), limit)
                if limit - reach < min_length:
                    reach = limit
                count = max(int((reach - cursor) / 3.0), 4)
                t = np.linspace(cursor, reach, count)
                u = np.linspace(0.0, 1.0, count)
                tilt = np.deg2rad(rng.normal(0.0, angle_jitter))
                middle = 0.5 * (cursor + reach)
                sideways = (t - middle) * np.tan(tilt) + rng.normal(0.0, bow) * 4.0 * u * (1.0 - u)
                base = centre + normal * offset
                strokes.append(base + direction[None, :] * t[:, None] + normal[None, :] * sideways[:, None])
                cursor = reach + rng.uniform(-10.0, 6.0)
    return strokes


def draw_outline(sheet: Sheet, outline: np.ndarray, *, width: float, pressure: float, wander: float,
                 lengths: tuple[float, float] = (150.0, 380.0)) -> None:
    spacing = 2.5
    base = resample(outline, spacing)
    drifted = drift(base, sheet.rng, amplitude=wander, wavelength=220.0, spacing=spacing, closed=True)
    for stroke in split_strokes(drifted, sheet.rng, spacing=spacing, lengths=lengths):
        nudge = sheet.rng.normal(0.0, wander * 0.35, 2)
        sheet.stroke(stroke + nudge, width=width * sheet.rng.uniform(0.9, 1.1),
                     pressure=pressure * sheet.rng.uniform(0.82, 1.0))


def draw_fold(sheet: Sheet, spine: Spine, *, width: float, pressure: float, fill: float = 1.0,
              wander: float = 1.2) -> None:
    """A fold worked up by going over its length several times, pressing hard."""
    widest = float(spine.radius.max()) * fill
    lanes = max(1, int(round(2.0 * widest / (width * 0.6))))
    count = len(spine.points)
    for lane in range(lanes):
        position = 0.0 if lanes == 1 else (lane / (lanes - 1)) * 2.0 - 1.0
        # The middle pass runs tip to tip; passes nearer the edges cover only the wide part.
        wide_enough = np.flatnonzero(spine.radius * fill >= abs(position) * widest * 0.8 + 1.0)
        first, last = (int(wide_enough[0]), int(wide_enough[-1])) if len(wide_enough) > 8 else (0, count - 1)
        first = max(0, first - int(sheet.rng.uniform(0, 8)))
        last = min(count - 1, last + int(sheet.rng.uniform(0, 8)))
        offset = np.minimum(spine.radius * fill, widest) * position * 0.6
        piece = (spine.points + normals(spine.points) * offset[:, None])[first:last + 1]
        if len(piece) < 24:
            continue
        piece = drift(piece, sheet.rng, amplitude=wander, wavelength=160.0, spacing=2.0, closed=False)
        if sheet.rng.random() < 0.5:
            piece = piece[::-1]
        sheet.stroke(piece, width=width, pressure=pressure * sheet.rng.uniform(0.85, 1.0), slim=0.3,
                     landing=0.6, lift=0.35)


def press_fold(sheet: Sheet, spine: Spine, *, pressure: float, gain: float = 0.85, floor: float = 4.0,
               wander: float = 1.6) -> None:
    """A fold drawn as one confident stroke that swells where the fold is widest."""
    points = drift(spine.points, sheet.rng, amplitude=wander, wavelength=180.0, spacing=2.0, closed=False)
    if sheet.rng.random() < 0.5:
        points = points[::-1]
        radius = spine.radius[::-1]
    else:
        radius = spine.radius
    sheet.stroke(points, width=2.0 * (radius * gain + floor), pressure=pressure,
                 slim=0.25, landing=0.7, lift=0.4)


def _inset(mask: np.ndarray, pixels: float) -> np.ndarray:
    return (ndi.distance_transform_edt(mask > 0.5) > pixels).astype(np.float32)


def _merge(mask: np.ndarray, pixels: float) -> np.ndarray:
    """A mask with gaps and notches narrower than about twice `pixels` bridged."""
    grown = ndi.distance_transform_edt(~(mask > 0.5)) <= pixels
    return (ndi.distance_transform_edt(grown) > pixels * 0.6).astype(np.float32)


def _near(mask: np.ndarray, pixels: float) -> np.ndarray:
    return (ndi.distance_transform_edt(~(mask > 0.5)) <= pixels).astype(np.float32)


FOLD_NAMES = ("left_prong", "right_prong", "trunk", "left_crease", "right_crease")


def _study(layers: Layers, anatomy: Anatomy, seed: int) -> np.ndarray:
    """Pigment coverage of the shaded study: searched contour, dark folds, hatched form."""
    rng = np.random.default_rng(seed)
    tooth = paper_tooth(rng)
    sheet = Sheet(rng)
    contour = resample(anatomy.outline, 2.5)

    # Light searching line first, then the committed contour over it.
    draw_outline(sheet, contour, width=11.0, pressure=0.30, wander=5.0, lengths=(220.0, 460.0))
    inner = _inset(layers.body, 9.0)
    shade_area = np.minimum(_merge(layers.shade_to_edge, 7.0), inner)
    for stroke in hatch(shade_area, rng, angle_deg=-52.0, spacing=16.0, min_length=26.0,
                        max_length=(110.0, 230.0), overshoot=(-2.0, 12.0)):
        sheet.stroke(stroke, width=9.5, pressure=rng.uniform(0.38, 0.54), lift=0.05)
    deep = np.minimum(shade_area, _near(layers.folds, 52.0))
    for stroke in hatch(deep, rng, angle_deg=-16.0, spacing=18.0, min_length=24.0, max_length=(70.0, 130.0)):
        sheet.stroke(stroke, width=9.0, pressure=rng.uniform(0.34, 0.46), lift=0.05)
    for name in FOLD_NAMES:
        draw_fold(sheet, getattr(anatomy, name), width=14.0, pressure=0.92, fill=1.12)
    draw_outline(sheet, contour, width=23.0, pressure=0.86, wander=1.8)
    return sheet.develop(tooth) * 0.94


def graphite_study(layers: Layers, anatomy: Anatomy, *, color: str, seed: int = 7) -> np.ndarray:
    """A shaded pencil study: searched contour, dark folds, hatched form."""
    return c.layer(_study(layers, anatomy, seed), c.hex_color(color))


def graphite_on_paper(layers: Layers, anatomy: Anatomy, *, paper: str, color: str, seed: int = 7) -> np.ndarray:
    """The shaded study on a kernel-shaped piece of paper, so one file serves both theme canvases."""
    # The paper reaches just past the contour line, so the line lies on it.
    paper_shape = c.fill_mask(contours(_near(layers.body, 8.0), smooth=3.0))
    return c.stack([
        c.layer(paper_shape, c.hex_color(paper)),
        c.layer(_study(layers, anatomy, seed), c.hex_color(color)),
    ])


def draw_weighted_outline(sheet: Sheet, outline: np.ndarray, emphasis: np.ndarray, *, width: float,
                          pressure: float, wander: float, swing: float = 0.35,
                          lengths: tuple[float, float] = (150.0, 380.0)) -> None:
    """The contour with its weight following `emphasis` (0 lightest .. 1 heaviest at each outline point)."""
    assert len(outline) == len(emphasis), (len(outline), len(emphasis))
    spacing = 2.5
    drifted = drift(outline, sheet.rng, amplitude=wander, wavelength=220.0, spacing=spacing, closed=True)
    for stroke in split_strokes(np.column_stack([drifted, emphasis]), sheet.rng, spacing=spacing, lengths=lengths):
        weight = 1.0 + swing * (2.0 * stroke[:, 2] - 1.0)
        nudge = sheet.rng.normal(0.0, wander * 0.35, 2)
        sheet.stroke(stroke[:, :2] + nudge, width=width * weight,
                     pressure=pressure * sheet.rng.uniform(0.82, 1.0) * (0.8 + 0.2 * float(weight.mean())))


def tonal_study(layers: Layers, anatomy: Anatomy, *, color: str, chalk: bool = False, seed: int = 11) -> np.ndarray:
    """A fully toned drawing: in graphite the shadows are worked, in chalk (for a dark ground) the lights.

    Either way the whole kernel carries tone, so it reads as a solid form and
    not only as an outline. No highlight streaks are left or added.
    """
    rng = np.random.default_rng(seed)
    tooth = paper_tooth(rng)
    sheet = Sheet(rng)
    contour = resample(anatomy.outline, 2.5)
    away = lit_side(contour)
    inner = _inset(layers.body, 8.0)
    shade = np.minimum(_merge(layers.shade_to_edge, 7.0), inner)
    # Each pass: area, stroke angle, spacing, stroke width, pressure range. The first
    # is laid with the side of the lead: broad, faint and grainy.
    if chalk:
        ridges = inner * (1.0 - _near(layers.folds, 9.0))
        lit = ridges * (1.0 - shade)
        passes = (
            (lit, -58.0, 24.0, 30.0, (0.20, 0.30)),
            (ridges, -44.0, 17.0, 9.0, (0.28, 0.40)),
            (lit, -52.0, 11.0, 10.0, (0.50, 0.68)),
        )
        emphasis = 1.0 - away
    else:
        passes = (
            (shade, -58.0, 24.0, 30.0, (0.16, 0.26)),
            (inner, -44.0, 22.0, 8.0, (0.18, 0.28)),
            (shade, -52.0, 13.0, 9.5, (0.40, 0.56)),
            (np.minimum(shade, _near(layers.folds, 52.0)), -16.0, 16.0, 9.0, (0.36, 0.48)),
        )
        emphasis = away
    for mask, angle, spacing, width, pressures in passes:
        for stroke in hatch(mask, rng, angle_deg=angle, spacing=spacing, min_length=24.0,
                            max_length=(110.0, 230.0), overshoot=(-2.0, 10.0)):
            sheet.stroke(stroke, width=width, pressure=rng.uniform(*pressures), lift=0.05)
    if not chalk:
        for name in FOLD_NAMES:
            draw_fold(sheet, getattr(anatomy, name), width=14.0, pressure=0.94, fill=1.15)
    draw_weighted_outline(sheet, contour, emphasis, width=20.0, pressure=0.9, wander=1.8)
    return c.layer(sheet.develop(tooth) * 0.94, c.hex_color(color))


def bold_pencil(layers: Layers, anatomy: Anatomy, *, color: str, seed: int = 13) -> np.ndarray:
    """The study redrawn with a blunt soft pencil, so that line and tone survive small sizes."""
    rng = np.random.default_rng(seed)
    # Drawn small and enlarged, so the paper's tooth looks coarse against the line.
    tooth = paper_tooth(rng, fine=1.5, coarse=4.4)
    sheet = Sheet(rng)
    contour = resample(anatomy.outline, 2.5)
    draw_outline(sheet, contour, width=20.0, pressure=0.32, wander=7.0, lengths=(240.0, 500.0))
    shade_area = np.minimum(_merge(layers.shade_to_edge, 9.0), _inset(layers.body, 16.0))
    for stroke in hatch(shade_area, rng, angle_deg=-52.0, spacing=30.0, min_length=40.0,
                        max_length=(120.0, 240.0), overshoot=(-4.0, 12.0)):
        sheet.stroke(stroke, width=17.0, pressure=rng.uniform(0.42, 0.60), lift=0.08)
    for name in FOLD_NAMES:
        fold = getattr(anatomy, name)
        press_fold(sheet, fold, pressure=0.5, gain=0.4, floor=7.0, wander=4.0)
        press_fold(sheet, fold, pressure=0.95, gain=0.45, floor=8.0)
    draw_outline(sheet, contour, width=42.0, pressure=0.9, wander=2.6, lengths=(200.0, 460.0))
    return c.layer(sheet.develop(tooth, soften=1.1, grain=0.13) * 0.95, c.hex_color(color))


def pencil_over_tones(layers: Layers, anatomy: Anatomy, *, base: str, shade: str, line: str,
                      seed: int = 19) -> np.ndarray:
    """Flat kernel and shading fills with the contour and the folds drawn over them in pencil."""
    rng = np.random.default_rng(seed)
    tooth = paper_tooth(rng)
    body = c.fill_mask([anatomy.outline])
    shade_mask = shade_fill(layers, fold_fill(layers, anatomy, body), body)
    sheet = Sheet(rng)
    contour = resample(anatomy.outline, 2.5)
    draw_outline(sheet, contour, width=11.0, pressure=0.30, wander=5.0, lengths=(220.0, 460.0))
    for name in FOLD_NAMES:
        draw_fold(sheet, getattr(anatomy, name), width=14.0, pressure=0.92, fill=1.12)
    draw_outline(sheet, contour, width=22.0, pressure=0.86, wander=1.8)
    return c.stack([
        c.layer(body, c.hex_color(base)),
        c.layer(shade_mask, c.hex_color(shade)),
        c.layer(sheet.develop(tooth) * 0.95, c.hex_color(line)),
    ])


def shaded_kernel(layers: Layers, anatomy: Anatomy, *, color: str, seed: int = 20) -> np.ndarray:
    """The solid kernel filled in with pencil: close hatching in two directions inside a firm contour."""
    rng = np.random.default_rng(seed)
    tooth = paper_tooth(rng)
    sheet = Sheet(rng)
    shape = cv2.resize(kernel_mask(anatomy), (MASTER_SIZE, MASTER_SIZE), interpolation=cv2.INTER_AREA)
    for angle, spacing, pressures in ((-52.0, 9.0, (0.70, 0.95)), (-38.0, 12.0, (0.50, 0.75))):
        for stroke in hatch(shape, rng, angle_deg=angle, spacing=spacing, min_length=10.0,
                            max_length=(120.0, 260.0), overshoot=(-5.0, 4.0)):
            sheet.stroke(stroke, width=12.0, pressure=rng.uniform(*pressures), landing=0.8, lift=0.4)
    for loop in contours(shape, smooth=2.0):
        draw_outline(sheet, resample(loop, 2.5), width=12.0, pressure=0.8, wander=1.4)
    return c.layer(sheet.develop(tooth, grain=0.16) * 0.96, c.hex_color(color))


def contour_sketch(layers: Layers, anatomy: Anatomy, *, color: str, seed: int = 21) -> np.ndarray:
    """A quick line sketch: the contour gone over twice, folds pressed in, no shading."""
    rng = np.random.default_rng(seed)
    tooth = paper_tooth(rng)
    sheet = Sheet(rng)
    contour = resample(anatomy.outline, 2.5)
    draw_outline(sheet, contour, width=18.0, pressure=0.44, wander=6.0, lengths=(240.0, 520.0))
    draw_outline(sheet, contour, width=27.0, pressure=0.88, wander=2.4, lengths=(180.0, 420.0))
    for name in FOLD_NAMES:
        fold = getattr(anatomy, name)
        press_fold(sheet, fold, pressure=0.5, wander=3.0)
        press_fold(sheet, fold, pressure=0.9, floor=6.0)
    for spine in (calm(anatomy.left_swoosh, 30.0, trim=(34, 8)), calm(anatomy.right_swoosh, 30.0, trim=(8, 8))):
        points = drift(spine.points, rng, amplitude=2.5, wavelength=200.0, spacing=2.0, closed=False)
        sheet.stroke(points, width=16.0, pressure=0.56, slim=0.3)
    return c.layer(sheet.develop(tooth) * 0.94, c.hex_color(color))


def colored_pencil(layers: Layers, anatomy: Anatomy, *, seed: int = 33, base: str = "#c49c62",
                    warm: str = "#d9b77f", shade: str = "#99693f", dark: str = "#4b3324") -> np.ndarray:
    """Colored pencil: a worked ochre ground, lighter and sienna strokes, umber line."""
    rng = np.random.default_rng(seed)
    tooth = paper_tooth(rng)
    contour = resample(anatomy.outline, 2.5)

    ground = Sheet(rng)
    for angle, spacing, pressure in ((-48.0, 8.0, 0.74), (-66.0, 10.0, 0.6), (-30.0, 12.0, 0.5)):
        for stroke in hatch(layers.body, rng, angle_deg=angle, spacing=spacing, max_length=(140.0, 300.0),
                            overshoot=(-7.0, 4.0)):
            ground.stroke(stroke, width=13.0, pressure=rng.uniform(0.85, 1.0) * pressure, lift=0.45, landing=0.8)

    inner = _inset(layers.body, 6.0)
    glow = Sheet(rng)
    lit = np.minimum(inner, 1.0 - layers.shade_to_edge)
    for stroke in hatch(lit, rng, angle_deg=-50.0, spacing=15.0, overshoot=(-6.0, 2.0)):
        glow.stroke(stroke, width=10.0, pressure=rng.uniform(0.35, 0.6), lift=0.1)

    shading = Sheet(rng)
    for stroke in hatch(np.minimum(layers.shade_to_edge, inner), rng, angle_deg=-50.0, spacing=10.5,
                        overshoot=(-3.0, 8.0)):
        shading.stroke(stroke, width=10.5, pressure=rng.uniform(0.55, 0.75), lift=0.1)

    line = Sheet(rng)
    for name in FOLD_NAMES:
        draw_fold(line, getattr(anatomy, name), width=13.0, pressure=0.92)
    draw_outline(line, contour, width=14.0, pressure=0.78, wander=2.0)

    return c.stack([
        c.layer(ground.develop(tooth, grain=0.2), c.hex_color(base)),
        c.layer(glow.develop(tooth) * 0.85, c.hex_color(warm)),
        c.layer(shading.develop(tooth) * 0.9, c.hex_color(shade)),
        c.layer(line.develop(tooth) * 0.95, c.hex_color(dark)),
    ])
