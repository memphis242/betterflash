"""Printmaking renderings: linocut, line engraving and pen stipple."""
from __future__ import annotations

import cv2
import numpy as np
from scipy import ndimage as ndi
from scipy.spatial import cKDTree

import common as c
from curves import Anatomy, Spine, normals, ribbon, seam_exit
from shapes import MASTER_SIZE, Layers, resample


def _field(rng: np.random.Generator, sigma_master: float) -> np.ndarray:
    """Smooth unit-variance noise at working resolution."""
    noise = rng.standard_normal((c.WORK_SIZE, c.WORK_SIZE)).astype(np.float32)
    blurred = cv2.GaussianBlur(noise, (0, 0), sigma_master * c.SUPERSAMPLE)
    return blurred / blurred.std()


def _lit_side(outline: np.ndarray) -> np.ndarray:
    """0..1 along the silhouette: 0 facing the light (upper left), 1 facing away."""
    tangent = np.roll(outline, -1, axis=0) - np.roll(outline, 1, axis=0)
    tangent /= np.maximum(np.hypot(tangent[:, 0], tangent[:, 1]), 1e-9)[:, None]
    normal = np.column_stack([tangent[:, 1], -tangent[:, 0]])
    centre = outline.mean(axis=0)
    outward = np.sign(((outline - centre) * normal).sum(axis=1).mean())
    facing = (normal * outward) @ (np.float64([1.0, 1.0]) / np.sqrt(2.0))
    return ndi.gaussian_filter1d(0.5 + 0.5 * facing, 12.0, mode="wrap")


def _dashes(spine: Spine, rng: np.random.Generator, *, lanes: int, lane_gap: float, length: tuple[float, float],
            gap: tuple[float, float], half_width: float, inset: float = 0.75) -> list[np.ndarray]:
    """Short tapered gouge marks running along a centerline in parallel lanes."""
    marks: list[np.ndarray] = []
    normal = normals(spine.points)
    spacing = float(np.hypot(*np.diff(spine.points, axis=0).T).mean())
    for lane in range(lanes):
        position = (lane - (lanes - 1) / 2.0) * lane_gap
        usable = np.flatnonzero(spine.radius * inset >= abs(position))
        if len(usable) < 8:
            continue
        cursor = int(usable[0]) + int(rng.uniform(0, 10))
        while cursor < usable[-1] - 6:
            steps = int(rng.uniform(*length) / spacing)
            stop = min(cursor + steps, int(usable[-1]))
            if stop - cursor >= 6:
                piece = spine.points[cursor:stop] + normal[cursor:stop] * (position + rng.normal(0.0, 1.2))
                u = np.linspace(0.0, 1.0, len(piece))
                profile = np.sin(np.pi * u) ** 0.7 * half_width * rng.uniform(0.75, 1.15)
                marks.append(ribbon(piece, profile, cap_steps=2))
            cursor = stop + int(rng.uniform(*gap) / spacing)
    return marks


def linocut(layers: Layers, anatomy: Anatomy, *, color: str, seed: int = 5) -> np.ndarray:
    """A one-block relief print: inked kernel, folds and lit ridges cut away."""
    rng = np.random.default_rng(seed)
    body = c.fill_mask([anatomy.outline])
    carved = np.maximum(c.upscale(layers.folds), c.fill_mask([seam_exit(anatomy)]))
    gouges: list[np.ndarray] = []
    for spine in (anatomy.left_swoosh, anatomy.right_swoosh, anatomy.left_low_swoosh, anatomy.right_low_swoosh):
        gouges += _dashes(spine, rng, lanes=3, lane_gap=15.0, length=(46.0, 110.0), gap=(12.0, 26.0), half_width=4.6)
    for loop in gouges:
        carved = np.maximum(carved, c.fill_mask([loop]))

    inked = body * (1.0 - carved)
    # A hand-cut edge is never quite true, and a hand-pulled print never quite solid.
    wobbly = cv2.GaussianBlur(inked, (0, 0), 1.6 * c.SUPERSAMPLE) + 0.13 * _field(rng, 5.0) + 0.05 * _field(rng, 1.2)
    near_block = cv2.GaussianBlur(body, (0, 0), 3.0 * c.SUPERSAMPLE) > 0.02
    edge = np.clip((wobbly - 0.5) * 6.0 + 0.5, 0.0, 1.0) * near_block
    salt = _field(rng, 0.7) + 0.6 * _field(rng, 9.0)
    pinholes = np.clip((salt - 2.15) * 4.0, 0.0, 1.0)
    density = 0.93 + 0.07 * np.clip(_field(rng, 26.0) * 0.5 + 0.5, 0.0, 1.0)
    return c.layer(edge * (1.0 - pinholes) * density, c.hex_color(color))


def engraving(layers: Layers, anatomy: Anatomy, *, color: str, period: float = 15.0,
              angle_deg: float = -32.0, scratchboard: bool = False) -> np.ndarray:
    """Tone carried by swelling parallel lines that bend over each lobe, with an incised contour.

    `scratchboard` renders for a dark ground: the lines carry light instead of shadow.
    """
    body_small = layers.body > 0.5
    lobes = body_small & ~(layers.folds > 0.5)
    height = cv2.GaussianBlur(ndi.distance_transform_edt(lobes).astype(np.float32), (0, 0), 14.0)
    height = cv2.resize(height, (c.WORK_SIZE, c.WORK_SIZE), interpolation=cv2.INTER_CUBIC)
    tone = c.upscale(cv2.GaussianBlur(np.select(
        [layers.folds > 0.5, layers.shade_to_edge > 0.5, layers.light > 0.5], [1.0, 0.50, 0.04], default=0.22,
    ).astype(np.float32), (0, 0), 5.0))

    folds = np.maximum(c.upscale(layers.folds), c.fill_mask([seam_exit(anatomy)]))
    ys, xs = np.mgrid[0:c.WORK_SIZE, 0:c.WORK_SIZE].astype(np.float32) / c.SUPERSAMPLE
    antialias = 2.0 / (period * c.SUPERSAMPLE)

    def lines(angle: float, thickness: np.ndarray, bend: float) -> np.ndarray:
        theta = np.deg2rad(angle)
        phase = (xs * np.sin(theta) + ys * np.cos(theta) + bend * height) / period
        distance = np.abs(phase - np.floor(phase) - 0.5) * 2.0
        return np.clip((thickness - distance) / antialias + 0.5, 0.0, 1.0) * (thickness > 0.02)

    if scratchboard:
        light_amount = 1.0 - tone
        ink = lines(angle_deg, 0.10 + 0.62 * light_amount ** 1.3, 0.34)
        ink = np.maximum(ink, lines(angle_deg + 58.0, np.clip((light_amount - 0.86) * 2.2, 0.0, 0.5), -0.22))
        ink *= 1.0 - folds
    else:
        ink = lines(angle_deg, 0.10 + 0.66 * tone ** 0.9, 0.34)
        ink = np.maximum(ink, lines(angle_deg + 58.0, np.clip((tone - 0.38) * 1.1, 0.0, 0.62), -0.22))
        ink = np.maximum(ink, folds)

    body = c.fill_mask([anatomy.outline])
    outline = resample(anatomy.outline, 2.0)
    weight = 7.0 + 9.0 * _lit_side(outline)
    surface, context = c.new_mask_surface()
    for index in range(len(outline)):
        nxt = (index + 1) % len(outline)
        context.set_line_width(float(weight[index]))
        context.move_to(*outline[index])
        context.line_to(*outline[nxt])
        context.stroke()
    contour = c.mask_array(surface)
    return c.layer(np.maximum(ink * body, contour), c.hex_color(color))


def _relax(density: np.ndarray, count: int, rng: np.random.Generator, iterations: int = 28) -> np.ndarray:
    """Blue-noise points distributed by a density map (weighted Lloyd relaxation)."""
    ys, xs = np.nonzero(density > 1e-4)
    weights = density[ys, xs].astype(np.float64)
    pixels = np.column_stack([xs, ys]).astype(np.float64)
    picks = rng.choice(len(pixels), size=count, replace=False, p=weights / weights.sum())
    points = pixels[picks] + rng.uniform(-0.5, 0.5, (count, 2))
    for _ in range(iterations):
        owner = cKDTree(points).query(pixels, workers=-1)[1]
        mass = np.bincount(owner, weights, minlength=count)
        cx = np.bincount(owner, weights * pixels[:, 0], minlength=count)
        cy = np.bincount(owner, weights * pixels[:, 1], minlength=count)
        alive = mass > 0
        points[alive] = np.column_stack([cx[alive] / mass[alive], cy[alive] / mass[alive]])
    return points


def stipple(layers: Layers, anatomy: Anatomy, *, color: str, seed: int = 11,
            dot_radius: float = 3.3, scratchboard: bool = False) -> np.ndarray:
    """Pen stipple: tone built from evenly spaced dots, as in a specimen plate."""
    rng = np.random.default_rng(seed)
    scale = 2
    small = MASTER_SIZE // scale
    tone = np.select(
        [layers.folds > 0.5, layers.shade_to_edge > 0.5, layers.light > 0.5], [1.0, 0.27, 0.012], default=0.07,
    ).astype(np.float32)
    if scratchboard:
        tone = np.select(
            [layers.folds > 0.5, layers.shade_to_edge > 0.5, layers.light > 0.5], [0.0, 0.13, 1.0], default=0.42,
        ).astype(np.float32)
    inside = ndi.distance_transform_edt(layers.body > 0.5)
    tone = cv2.GaussianBlur(tone, (0, 0), 2.5) * (inside > dot_radius + 5.0)
    density = cv2.resize(tone, (small, small), interpolation=cv2.INTER_AREA)
    # In the darkest tone the dots sit shoulder to shoulder without merging.
    closest = 2.0 * dot_radius * 1.12
    dots = int(float(tone.sum()) / (0.866 * closest * closest))
    points = _relax(density, dots, rng) * scale + scale / 2.0

    surface, context = c.new_mask_surface()
    for x, y in points:
        radius = dot_radius * rng.uniform(0.82, 1.14)
        context.arc(x, y, radius, 0.0, 2.0 * np.pi)
        context.fill()
    outline = resample(anatomy.outline, 2.0)
    weight = 5.5 + 5.0 * _lit_side(outline)
    for index in range(len(outline)):
        nxt = (index + 1) % len(outline)
        context.set_line_width(float(weight[index]))
        context.move_to(*outline[index])
        context.line_to(*outline[nxt])
        context.stroke()
    return c.layer(c.mask_array(surface), c.hex_color(color))
