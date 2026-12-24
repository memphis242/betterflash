"""Flat and simplified renderings: no gradients, highlights, or sticker rim."""
from __future__ import annotations

import cv2
import numpy as np
from scipy import ndimage as ndi

import common as c
from curves import Anatomy, Spine, calm, ribbon, seam_exit, taper
from shapes import Layers, contours


def _grow(mask: np.ndarray, pixels: float) -> np.ndarray:
    """A soft mask grown (or shrunk, when negative) by a pixel distance at master scale."""
    binary = mask > 0.5
    if pixels >= 0:
        distance = ndi.distance_transform_edt(~binary)
        grown = distance <= pixels
    else:
        distance = ndi.distance_transform_edt(binary)
        grown = distance > -pixels
    return cv2.GaussianBlur(grown.astype(np.float32), (0, 0), 1.2)


def _bridge(mask: np.ndarray, pixels: float) -> np.ndarray:
    """A soft mask with notches and gaps narrower than about twice `pixels` closed."""
    grown = ndi.distance_transform_edt(~(mask > 0.5)) <= pixels
    closed = ndi.distance_transform_edt(grown) > pixels
    return cv2.GaussianBlur(closed.astype(np.float32), (0, 0), 1.2)


def fold_fill(layers: Layers, anatomy: Anatomy, body: np.ndarray) -> np.ndarray:
    """The traced folds, carried out through the bottom dent, at working resolution."""
    return np.maximum(c.fill_mask(contours(layers.folds, smooth=1.5)), c.fill_mask([seam_exit(anatomy)])) * body


def shade_fill(layers: Layers, fold_mask: np.ndarray, body: np.ndarray) -> np.ndarray:
    """The form shading as clean flat shapes at working resolution."""
    shade_small = _bridge(layers.shade_to_edge, 9.0) > 0.5
    # Slivers of base tone stranded between shading, folds and the edge join the shading.
    folds_small = cv2.resize(fold_mask, layers.body.shape[::-1], interpolation=cv2.INTER_AREA) > 0.3
    base_small = (layers.body > 0.5) & ~shade_small & ~folds_small
    labels, count = ndi.label(base_small)
    sizes = ndi.sum(base_small, labels, index=range(1, count + 1))
    slivers = np.isin(labels, [i + 1 for i, size in enumerate(sizes) if size < 3000.0])
    shade_small = _bridge((shade_small | slivers).astype(np.float32), 4.0)
    return c.fill_mask(contours(shade_small, smooth=3.0, min_area=900.0)) * body


def flat_tones(layers: Layers, anatomy: Anatomy, *, base: str, shade: str, fold: str) -> np.ndarray:
    """The present drawing as three flat fills: kernel, form shading, folds."""
    body = c.fill_mask([anatomy.outline])
    fold_mask = fold_fill(layers, anatomy, body)
    shade_mask = shade_fill(layers, fold_mask, body)
    return c.stack([
        c.layer(body, c.hex_color(base)),
        c.layer(shade_mask, c.hex_color(shade)),
        c.layer(fold_mask, c.hex_color(fold)),
    ])


def two_tones(layers: Layers, anatomy: Anatomy, *, base: str, fold: str) -> np.ndarray:
    """Kernel and folds only: the flat drawing without its form shading."""
    body = c.fill_mask([anatomy.outline])
    return c.stack([
        c.layer(body, c.hex_color(base)),
        c.layer(fold_fill(layers, anatomy, body), c.hex_color(fold)),
    ])


def cast_shade(layers: Layers, anatomy: Anatomy, *, base: str, shade: str, fold: str,
               reach: float = 44.0) -> np.ndarray:
    """Three flat fills with the shading redrawn as one shadow falling away from the upper left.

    Every ridge is shaded where a step of `reach` pixels toward the lower right
    leaves it: along the near side of each fold and the far edge of the kernel.
    """
    body = c.fill_mask([anatomy.outline])
    fold_mask = fold_fill(layers, anatomy, body)
    ridges = body * (1.0 - fold_mask)
    steps = int(round(reach * c.SUPERSAMPLE / np.sqrt(2.0)))
    off_ridge = cv2.dilate(1.0 - ridges, np.eye(steps, dtype=np.uint8), anchor=(0, 0))
    shade_mask = _round_corners(ridges * off_ridge, 4.0) * ridges
    return c.stack([
        c.layer(body, c.hex_color(base)),
        c.layer(shade_mask, c.hex_color(shade)),
        c.layer(fold_mask, c.hex_color(fold)),
    ])


def _round_corners(mask: np.ndarray, radius: float) -> np.ndarray:
    """A working-resolution mask with corners eased to roughly `radius` master pixels."""
    blurred = cv2.GaussianBlur(mask, (0, 0), radius * c.SUPERSAMPLE / 1.5)
    hard = (blurred > 0.5).astype(np.float32)
    return cv2.GaussianBlur(hard, (0, 0), 0.8)


def _seam_cut(anatomy: Anatomy, gap: float, *, mouth: float) -> np.ndarray:
    """The seam as a gap that opens out to the width of the cleft where it meets it."""
    seam = anatomy.seam
    along = np.linspace(0.0, 1.0, len(seam.points))
    opening = np.clip(1.0 - along / 0.3, 0.0, 1.0) ** 1.6
    return ribbon(seam.points, gap / 2 + (mouth - gap) / 2 * opening)


def _cut(spine: Spine, *, gain: float, floor: float, ease: tuple[float, float]) -> np.ndarray:
    """A fold rebuilt as a tapered ribbon: its own width profile, widened for legibility."""
    profile = taper(len(spine.points), start=ease[0], end=ease[1])
    return ribbon(spine.points, (spine.radius * gain + floor) * profile)


def _keep_apart(spine: Spine, other: Spine, clearance: float) -> Spine:
    """The line pushed sideways wherever it comes within `clearance` pixels of another line."""
    delta = spine.points[:, None, :] - other.points[None, :, :]
    gaps = np.hypot(delta[..., 0], delta[..., 1])
    rows = np.arange(len(gaps))
    nearest = gaps.argmin(axis=1)
    gap = gaps[rows, nearest]
    away = delta[rows, nearest] / np.maximum(gap, 1e-9)[:, None]
    pushed = spine.points + away * np.clip(clearance - gap, 0.0, None)[:, None]
    return Spine(points=ndi.gaussian_filter1d(pushed, 14.0, axis=0, mode="nearest"), radius=spine.radius)


def kernel_mask(anatomy: Anatomy, *, seam_gap: float = 36.0, mouth: float = 56.0,
                crease: tuple[float, float] = (0.95, 7.0), swoosh: float = 12.0, low_swoosh: float = 0.0,
                corner: float = 5.0) -> np.ndarray:
    """The silhouette split by the seam and cut by its folds, at working resolution.

    `crease` is (gain on each crease's own width, added half-width). `swoosh`
    and `low_swoosh` are the half-widths of the upper and lower curves; 0
    leaves them out.
    """
    body = c.fill_mask([anatomy.outline])
    cuts = [
        _seam_cut(anatomy, seam_gap, mouth=mouth),
        _cut(calm(anatomy.left_crease, 44.0, trim=(0, 26)), gain=crease[0], floor=crease[1], ease=(40, 90)),
        _cut(calm(anatomy.right_crease, 44.0), gain=crease[0], floor=crease[1], ease=(40, 40)),
    ]
    if swoosh > 0.0:
        cuts += [
            _cut(calm(anatomy.left_swoosh, 30.0, trim=(34, 0)), gain=0.0, floor=swoosh, ease=(22, 30)),
            _cut(calm(anatomy.right_swoosh, 30.0), gain=0.0, floor=swoosh, ease=(22, 30)),
        ]
    if low_swoosh > 0.0:
        # The lower-left curve runs close beside the crease; it is moved off far enough to leave kernel between.
        left_crease = calm(anatomy.left_crease, 44.0, trim=(0, 26))
        apart = float(left_crease.radius.max()) * crease[0] + crease[1] + low_swoosh + 46.0
        left_low = _keep_apart(calm(anatomy.left_low_swoosh, 30.0, trim=(20, 70)), left_crease, apart)
        cuts += [
            _cut(left_low, gain=0.0, floor=low_swoosh, ease=(40, 60)),
            _cut(calm(anatomy.right_low_swoosh, 30.0, trim=(8, 8)), gain=0.0, floor=low_swoosh, ease=(26, 26)),
        ]
    cut_mask = np.zeros_like(body)
    for loop in cuts:
        cut_mask = np.maximum(cut_mask, c.fill_mask([loop]))
    return _round_corners(body * (1.0 - cut_mask), corner)


def solid_kernel(layers: Layers, anatomy: Anatomy, *, color: str, **shape: float | tuple[float, float]) -> np.ndarray:
    """One flat silhouette, split by the seam and cut by its main folds."""
    return c.layer(kernel_mask(anatomy, **shape), c.hex_color(color))


def two_halves(layers: Layers, anatomy: Anatomy, *, color: str, gap: float = 46.0) -> np.ndarray:
    """The essence: two lobes facing each other across the seam."""
    body = c.fill_mask([anatomy.outline])
    cut_mask = c.fill_mask([_seam_cut(anatomy, gap, mouth=60.0)])
    return c.layer(_round_corners(body * (1.0 - cut_mask), 16.0), c.hex_color(color))


def monoline(layers: Layers, anatomy: Anatomy, *, color: str, weight: float = 34.0) -> np.ndarray:
    """Even-weight line drawing: silhouette, seam, two creases, two upper curves."""
    body = c.fill_mask([anatomy.outline])
    inset = c.fill_mask(contours(_grow(layers.body, -weight), smooth=4.0))
    outline = body - inset * body
    seam = anatomy.seam.points
    inner = [seam[(seam[:, 1] > anatomy.notch[1] + weight * 0.5) & (seam[:, 1] < anatomy.dimple[1] - weight * 0.5)]]
    for spine, trim in ((anatomy.left_crease, (14, 34)), (anatomy.right_crease, (14, 14)),
                        (anatomy.left_swoosh, (40, 10)), (anatomy.right_swoosh, (10, 10))):
        inner.append(calm(spine, 40.0, trim=trim).points)
    lines = c.stroke_mask(inner, weight, closed=False)
    return c.layer(np.maximum(outline, lines * body), c.hex_color(color))
