"""Tonal layers and smooth outlines extracted from the BetterFlash walnut master.

Every restyled variant is derived from these layers, so the drawing stays the
same walnut while only its rendering changes.
"""
from __future__ import annotations

import functools
from dataclasses import dataclass

import cv2
import numpy as np
from scipy import ndimage as ndi

MASTER_SIZE = 1254


class MasterError(ValueError):
    """The master image cannot be used as the source drawing."""


@dataclass(frozen=True)
class Layers:
    """Soft (0..1 float32) coverage masks in master pixel coordinates."""

    body: np.ndarray    # whole kernel silhouette, outline included, ivory rim excluded
    ink: np.ndarray     # dark outline ring plus the dark folds
    ring: np.ndarray    # outline ring alone
    folds: np.ndarray   # dark folds alone (seam and the two sweeping creases)
    shade: np.ndarray   # mid-tone form shading
    light: np.ndarray   # glossy highlights of the source drawing
    folds_to_edge: np.ndarray  # folds continued through the outline to the silhouette
    shade_to_edge: np.ndarray  # shading continued through the outline to the silhouette
    tone: np.ndarray    # continuous darkness, 0 (lightest) .. 1 (fold black)
    ring_width: float   # typical outline thickness in pixels


def _soft(mask: np.ndarray, sigma: float = 1.2) -> np.ndarray:
    return cv2.GaussianBlur(mask.astype(np.float32), (0, 0), sigma)


def _largest_component(mask: np.ndarray) -> np.ndarray:
    labels, count = ndi.label(mask)
    assert count >= 1, "expected at least one connected region"
    sizes = ndi.sum(mask, labels, index=range(1, count + 1))
    return labels == (1 + int(np.argmax(sizes)))


def _disk(radius: int) -> np.ndarray:
    return cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (2 * radius + 1, 2 * radius + 1))


def _open(mask: np.ndarray, radius: int) -> np.ndarray:
    return cv2.morphologyEx(mask.astype(np.uint8), cv2.MORPH_OPEN, _disk(radius)).astype(bool)


@functools.lru_cache(maxsize=2)
def load_layers(master_path: str) -> Layers:
    image = cv2.imread(master_path, cv2.IMREAD_UNCHANGED)
    if image is None:
        raise MasterError(f"MASTER_UNREADABLE: cannot read {master_path} as an image.")
    if image.shape != (MASTER_SIZE, MASTER_SIZE, 4):
        raise MasterError(
            f"MASTER_FORMAT: {master_path} is {image.shape[1]}x{image.shape[0]} with {image.shape[2] if image.ndim == 3 else 1} "
            f"channel(s); expected a {MASTER_SIZE}x{MASTER_SIZE} RGBA PNG.")

    alpha = image[:, :, 3].astype(np.float32) / 255.0
    lab = cv2.cvtColor(image[:, :, :3], cv2.COLOR_BGR2LAB).astype(np.float32)
    lightness = lab[:, :, 0] * (100.0 / 255.0)
    chroma = np.hypot(lab[:, :, 1] - 128.0, lab[:, :, 2] - 128.0)
    opaque = alpha > 0.5

    rim = opaque & (lightness > 85.0) & (chroma < 15.0)
    body = _largest_component(ndi.binary_fill_holes(_open(opaque & ~rim, 2)))

    ink_raw = body & (lightness < 42.0)
    inside = ndi.distance_transform_edt(body)

    # Outline thickness: the depth from the silhouette edge at which ink stops
    # covering most of the band (folds joining the outline are the minority).
    ring_width = 0.0
    for depth in range(4, 40):  # the outermost pixels are the anti-aliased edge
        band = body & (inside > depth - 1) & (inside <= depth)
        if ink_raw[band].mean() < 0.5:
            ring_width = float(depth - 1)
            break
    if not 4.0 <= ring_width <= 30.0:
        raise MasterError(
            f"MASTER_OUTLINE: measured an outline {ring_width:.0f} px thick; the tracer expects the walnut "
            "master with its dark outline of roughly 14 to 22 px.")

    # Ink deeper than the typical outline is a fold only where it reaches well
    # into the kernel; shallow leftovers are stretches of thicker outline.
    ring = body & (inside <= ring_width + 1.0)
    deep_ink = _open(ink_raw & ~ring, 2)
    labels, count = ndi.label(deep_ink)
    depth_of = ndi.maximum(inside, labels, index=range(1, count + 1)) if count else []
    fold_ids = [i + 1 for i, depth in enumerate(depth_of) if depth > 2.5 * ring_width]
    folds = np.isin(labels, fold_ids)
    ink = ink_raw | ring
    ring = ink & ~folds

    shade = _open(body & ~ink & (lightness >= 42.0) & (lightness < 67.0), 4) & ~ring
    light = _open(body & ~ink & (lightness > 83.0), 2)

    # With the outline removed, each outline pixel takes over the tone of the
    # nearest pixel inside it, so fills run cleanly out to the silhouette.
    interior = body & ~ring
    nearest = ndi.distance_transform_edt(~interior, return_indices=True)[1]
    folds_to_edge = body & folds[nearest[0], nearest[1]]
    shade_to_edge = body & shade[nearest[0], nearest[1]] & ~folds_to_edge

    tone = np.select(
        [ink, shade, light],
        [1.0, 0.50, 0.0],
        default=0.16,
    ).astype(np.float32)
    tone = np.where(body, tone, 0.0).astype(np.float32)

    return Layers(
        body=_soft(body), ink=_soft(ink), ring=_soft(ring), folds=_soft(folds),
        shade=_soft(shade), light=_soft(light),
        folds_to_edge=_soft(folds_to_edge), shade_to_edge=_soft(shade_to_edge),
        tone=cv2.GaussianBlur(tone, (0, 0), 2.0), ring_width=ring_width,
    )


def contours(soft_mask: np.ndarray, *, upsample: int = 4, min_area: float = 60.0,
             smooth: float = 2.0) -> list[np.ndarray]:
    """Closed sub-pixel outlines (N x 2 float arrays, master coordinates).

    Outer boundaries wind one way and holes the other, so an even-odd or
    non-zero fill of all returned loops reproduces the mask.
    """
    big = cv2.resize(soft_mask, None, fx=upsample, fy=upsample, interpolation=cv2.INTER_CUBIC)
    binary = (big > 0.5).astype(np.uint8)
    found, _ = cv2.findContours(binary, cv2.RETR_CCOMP, cv2.CHAIN_APPROX_NONE)
    loops: list[np.ndarray] = []
    for loop in found:
        points = loop[:, 0, :].astype(np.float64)
        if abs(cv2.contourArea(loop)) < min_area * upsample * upsample:
            continue
        points = (points + 0.5) / upsample - 0.5
        if smooth > 0:
            points = ndi.gaussian_filter1d(points, smooth * upsample, axis=0, mode="wrap")
        loops.append(points)
    return loops


def resample(points: np.ndarray, spacing: float, *, closed: bool = True) -> np.ndarray:
    """Points re-spaced evenly along the polyline."""
    pts = np.vstack([points, points[:1]]) if closed else points
    seg = np.hypot(*np.diff(pts, axis=0).T)
    dist = np.concatenate([[0.0], np.cumsum(seg)])
    count = max(4, int(round(dist[-1] / spacing)))
    targets = np.linspace(0.0, dist[-1], count, endpoint=not closed)
    return np.column_stack([np.interp(targets, dist, pts[:, 0]), np.interp(targets, dist, pts[:, 1])])
