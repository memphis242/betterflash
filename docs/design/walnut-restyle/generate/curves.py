"""Fold centerlines with their width profiles, and strokes rebuilt from them."""
from __future__ import annotations

from collections import deque
from dataclasses import dataclass

import numpy as np
from scipy import ndimage as ndi

from shapes import Layers, contours, resample
from skeleton import thin


@dataclass(frozen=True)
class Spine:
    """A smooth open centerline and the half-width of its source shape along it."""

    points: np.ndarray   # N x 2, evenly spaced, master coordinates
    radius: np.ndarray   # N, half-width of the traced shape at each point

    def length(self) -> float:
        return float(np.hypot(*np.diff(self.points, axis=0).T).sum())


def _shortest_path(skeleton: np.ndarray, start: tuple[float, float], goal: tuple[float, float]) -> np.ndarray:
    ys, xs = np.where(skeleton)
    pixels = np.column_stack([xs, ys])

    def snap(target: tuple[float, float]) -> tuple[int, int]:
        index = int(np.argmin(((pixels - np.float64(target)) ** 2).sum(axis=1)))
        return int(pixels[index, 0]), int(pixels[index, 1])

    origin, destination = snap(start), snap(goal)
    previous: dict[tuple[int, int], tuple[int, int] | None] = {origin: None}
    queue = deque([origin])
    height, width = skeleton.shape
    while queue:
        x, y = queue.popleft()
        if (x, y) == destination:
            break
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (1, -1), (-1, 1), (-1, -1)):
            nx, ny = x + dx, y + dy
            if 0 <= nx < width and 0 <= ny < height and skeleton[ny, nx] and (nx, ny) not in previous:
                previous[(nx, ny)] = (x, y)
                queue.append((nx, ny))
    assert destination in previous, f"no skeleton path from {start} to {goal}"
    path = []
    node: tuple[int, int] | None = destination
    while node is not None:
        path.append(node)
        node = previous[node]
    return np.float64(path[::-1])


def _smooth_open(points: np.ndarray, sigma_px: float, spacing: float) -> np.ndarray:
    even = resample(points, spacing, closed=False)
    smoothed = ndi.gaussian_filter1d(even, sigma_px / spacing, axis=0, mode="nearest")
    smoothed[0], smoothed[-1] = even[0], even[-1]
    return smoothed


def spine(mask: np.ndarray, start: tuple[float, float], goal: tuple[float, float],
          *, smooth: float = 14.0, spacing: float = 2.0,
          extend: tuple[bool, bool] = (True, True)) -> Spine:
    """The centerline of a thin shape between two points near its ends."""
    binary = mask > 0.5
    path = _shortest_path(thin(binary), start, goal)
    inside = ndi.distance_transform_edt(binary)
    # The skeleton stops short of pointed tips; carry each requested end on to its tip.
    for end, wanted in zip((0, -1), extend, strict=True):
        if not wanted:
            continue
        anchor = path[end]
        inner = path[min(12, len(path) - 1)] if end == 0 else path[max(-13, -len(path))]
        direction = anchor - inner
        direction /= max(np.hypot(*direction), 1e-9)
        reach = 0.0
        while reach < 80.0:
            probe = anchor + direction * (reach + 1.0)
            x, y = int(round(probe[0])), int(round(probe[1]))
            if not (0 <= x < binary.shape[1] and 0 <= y < binary.shape[0]) or not binary[y, x]:
                break
            reach += 1.0
        tip = anchor + direction * reach
        path = np.vstack([tip, path]) if end == 0 else np.vstack([path, tip])
    points = _smooth_open(path, smooth, spacing)
    radius = ndi.map_coordinates(inside, [points[:, 1], points[:, 0]], order=1, mode="nearest")
    radius = ndi.gaussian_filter1d(radius, smooth / spacing, mode="nearest")
    return Spine(points=points, radius=radius)


def normals(points: np.ndarray) -> np.ndarray:
    tangent = np.gradient(points, axis=0)
    tangent /= np.maximum(np.hypot(tangent[:, 0], tangent[:, 1]), 1e-9)[:, None]
    return np.column_stack([-tangent[:, 1], tangent[:, 0]])


def ribbon(points: np.ndarray, half_width: np.ndarray, *, cap_steps: int = 10) -> np.ndarray:
    """A closed outline around a centerline with a varying half-width and round ends."""
    assert len(points) == len(half_width)
    normal = normals(points)
    left = points + normal * half_width[:, None]
    right = points - normal * half_width[:, None]

    def cap(center: np.ndarray, start: np.ndarray, radius: float) -> np.ndarray:
        if radius < 0.3:
            return np.empty((0, 2))
        base = np.arctan2(start[1] - center[1], start[0] - center[0])
        # Sweep the half-turn that bulges away from the line, not back into it.
        angles = base - np.linspace(0.0, np.pi, cap_steps + 2)[1:-1]
        return center + radius * np.column_stack([np.cos(angles), np.sin(angles)])

    end_cap = cap(points[-1], left[-1], float(half_width[-1]))
    start_cap = cap(points[0], right[0], float(half_width[0]))
    return np.vstack([left, end_cap, right[::-1], start_cap])


def calm(spine: Spine, sigma_px: float, *, trim: tuple[int, int] = (0, 0)) -> Spine:
    """The same line with its small wobbles smoothed away and its ends optionally shortened."""
    spacing = float(np.hypot(*np.diff(spine.points, axis=0).T).mean())
    stop = len(spine.points) - trim[1]
    points = spine.points[trim[0]:stop]
    radius = spine.radius[trim[0]:stop]
    smooth = ndi.gaussian_filter1d(points, sigma_px / spacing, axis=0, mode="nearest")
    # Smoothing pulls the ends inward; blend back so the line keeps its length.
    weight = np.minimum(np.linspace(0.0, 1.0, len(points)), np.linspace(1.0, 0.0, len(points)))
    weight = np.clip(weight * len(points) * spacing / (2.0 * sigma_px), 0.0, 1.0)[:, None]
    even_radius = ndi.gaussian_filter1d(radius, sigma_px / spacing, mode="nearest")
    return Spine(points=points * (1.0 - weight) + smooth * weight, radius=even_radius)


def lit_side(outline: np.ndarray) -> np.ndarray:
    """0..1 along the silhouette: 0 facing the light (upper left), 1 facing away."""
    tangent = np.roll(outline, -1, axis=0) - np.roll(outline, 1, axis=0)
    tangent /= np.maximum(np.hypot(tangent[:, 0], tangent[:, 1]), 1e-9)[:, None]
    normal = np.column_stack([tangent[:, 1], -tangent[:, 0]])
    centre = outline.mean(axis=0)
    outward = np.sign(((outline - centre) * normal).sum(axis=1).mean())
    facing = (normal * outward) @ (np.float64([1.0, 1.0]) / np.sqrt(2.0))
    return ndi.gaussian_filter1d(0.5 + 0.5 * facing, 12.0, mode="wrap")


def seam_exit(anatomy: Anatomy) -> np.ndarray:
    """The short run that carries the seam out through the bottom dent of the silhouette."""
    trunk = anatomy.trunk
    points = np.linspace(trunk.points[-8], anatomy.dimple + np.float64([0.0, 16.0]), 16)
    return ribbon(points, np.full(len(points), float(trunk.radius[-8])))


def taper(count: int, *, start: float, end: float) -> np.ndarray:
    """A 0..1 profile easing in over `start` samples and out over `end` samples."""
    profile = np.ones(count)
    if start > 0:
        n = min(int(start), count)
        profile[:n] = np.sin(np.linspace(0.0, np.pi / 2, n)) ** 1.0
    if end > 0:
        n = min(int(end), count)
        profile[-n:] = np.minimum(profile[-n:], np.sin(np.linspace(np.pi / 2, 0.0, n)))
    return profile


@dataclass(frozen=True)
class Anatomy:
    """The named lines of the walnut drawing."""

    outline: np.ndarray      # closed silhouette loop
    notch: np.ndarray        # deepest point of the top cleft
    dimple: np.ndarray       # the small dent at the bottom between the halves
    seam: Spine              # single midline from the cleft to the bottom dent
    left_prong: Spine        # the two upper arms of the forked seam
    right_prong: Spine
    trunk: Spine             # the seam below the fork
    left_crease: Spine
    right_crease: Spine
    left_swoosh: Spine       # upper-lobe S curves (the source's highlight streaks)
    right_swoosh: Spine
    left_low_swoosh: Spine
    right_low_swoosh: Spine


def anatomy(layers: Layers) -> Anatomy:
    outline = max(contours(layers.body, smooth=3.0), key=len)
    outline = resample(outline, 1.5)
    centre_x = 632.0
    near_mid = np.abs(outline[:, 0] - centre_x) < 60.0
    top = outline[near_mid & (outline[:, 1] < 627.0)]
    bottom = outline[near_mid & (outline[:, 1] > 627.0)]
    notch = top[np.argmax(top[:, 1])]
    dimple = bottom[np.argmin(bottom[:, 1])]

    folds = layers.folds
    left_prong = spine(folds, (582, 228), (628, 655), extend=(True, False))
    right_prong = spine(folds, (693, 268), (634, 650), extend=(True, False))
    trunk = spine(folds, (629, 663), (617, 1050), extend=(False, True))
    left_crease = spine(folds, (335, 515), (548, 1010), smooth=18.0, extend=(True, False))
    right_crease = spine(folds, (963, 548), (716, 962), smooth=18.0)

    # One midline for the simplified marks: straight down from the cleft
    # between the two prongs, then along the trunk, and on to the bottom dent.
    fork = trunk.points[0]
    upper = np.linspace(notch + np.float64([0.0, -14.0]), fork, 40)
    lower = np.vstack([trunk.points, np.linspace(trunk.points[-1], dimple + np.float64([0.0, 14.0]), 12)[1:]])
    seam_points = _smooth_open(np.vstack([upper, lower]), 26.0, 2.0)
    seam_radius = np.interp(
        np.linspace(0.0, 1.0, len(seam_points)),
        np.linspace(0.0, 1.0, len(trunk.radius)), trunk.radius)

    light = layers.light
    return Anatomy(
        outline=outline, notch=notch, dimple=dimple,
        seam=Spine(seam_points, seam_radius),
        left_prong=left_prong, right_prong=right_prong, trunk=trunk,
        left_crease=left_crease, right_crease=right_crease,
        left_swoosh=spine(light, (440, 200), (533, 676), smooth=22.0),
        right_swoosh=spine(light, (800, 232), (890, 585), smooth=22.0),
        left_low_swoosh=spine(light, (205, 600), (548, 1058), smooth=22.0),
        right_low_swoosh=spine(light, (742, 1000), (930, 898), smooth=22.0),
    )
