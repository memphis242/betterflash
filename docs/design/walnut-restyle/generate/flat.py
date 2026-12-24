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


def flat_tones(layers: Layers, anatomy: Anatomy, *, base: str, shade: str, fold: str) -> np.ndarray:
    """The present drawing as three flat fills: kernel, form shading, folds."""
    body = c.fill_mask([anatomy.outline])
    fold_mask = np.maximum(c.fill_mask(contours(layers.folds, smooth=1.5)), c.fill_mask([seam_exit(anatomy)])) * body
    shade_small = _bridge(layers.shade_to_edge, 9.0) > 0.5
    # Slivers of base tone stranded between shading, folds and the edge join the shading.
    folds_small = cv2.resize(fold_mask, layers.body.shape[::-1], interpolation=cv2.INTER_AREA) > 0.3
    base_small = (layers.body > 0.5) & ~shade_small & ~folds_small
    labels, count = ndi.label(base_small)
    sizes = ndi.sum(base_small, labels, index=range(1, count + 1))
    slivers = np.isin(labels, [i + 1 for i, size in enumerate(sizes) if size < 3000.0])
    shade_small = _bridge((shade_small | slivers).astype(np.float32), 4.0)
    shade_mask = c.fill_mask(contours(shade_small, smooth=3.0, min_area=900.0)) * body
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


def solid_kernel(layers: Layers, anatomy: Anatomy, *, color: str, seam_gap: float = 36.0) -> np.ndarray:
    """One flat silhouette, split by the seam and cut by its main folds."""
    body = c.fill_mask([anatomy.outline])
    cuts = [
        _seam_cut(anatomy, seam_gap, mouth=56.0),
        _cut(calm(anatomy.left_crease, 44.0, trim=(0, 26)), gain=0.95, floor=7.0, ease=(40, 90)),
        _cut(calm(anatomy.right_crease, 44.0), gain=0.95, floor=7.0, ease=(40, 40)),
        _cut(calm(anatomy.left_swoosh, 30.0, trim=(34, 0)), gain=0.0, floor=12.0, ease=(22, 30)),
        _cut(calm(anatomy.right_swoosh, 30.0), gain=0.0, floor=12.0, ease=(22, 30)),
    ]
    cut_mask = np.zeros_like(body)
    for loop in cuts:
        cut_mask = np.maximum(cut_mask, c.fill_mask([loop]))
    return c.layer(_round_corners(body * (1.0 - cut_mask), 5.0), c.hex_color(color))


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
