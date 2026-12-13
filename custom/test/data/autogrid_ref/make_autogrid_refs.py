#!/usr/bin/env python3
"""Writes the Auto Grid acceptance reference plans (custom/test/data/autogrid_ref/*.plan).

Each plan is what a tag grid should be, from the rules TagGridPath.h documents, written without Tag Tracker's own
lane layout, as a stock QGC Survey between plain waypoints: QGC's mission-start items (camera mode, flight speed), the
lead-in waypoint, one Survey with the options §14 lists, the lead-out waypoint, and the waypoint back at the origin.
Change 9's lanes along the heading have no lead-in or lead-out.
AutoGridAcceptanceTest loads them with QGC's own plan loader and compares the mission QGC makes from them with
TagGridItem's, item for item (but for the camera mode, which QGC adds only for a Survey).

A stock Survey lays its lanes out from its polygon's bounding box, so each plan's polygon is moved to put the lanes
on the grid's rows (Change 5). TagGridItem lays its lanes on the rows directly and needs neither that nor the
widening for a lane on a polygon edge, which lengthens the lanes: no plan here has that tie.

The Survey items are left empty: QGC flies a loaded survey's stored items verbatim, so the test has QGC regenerate
them from the file's options. Run from this directory: python3 make_autogrid_refs.py
"""

from __future__ import annotations

import json
import math
from dataclasses import dataclass
from pathlib import Path

# QGCGeo::convertGeoToNed / convertNedToGeo (GeographicLib::LocalCartesian, WGS84): Survey's local plane, and since
# Change 5 the §4 cell frame too (a local plane at the origin)
WGS84_A_M = 6378137.0
WGS84_F = 1.0 / 298.257223563
WGS84_E2 = WGS84_F * (2.0 - WGS84_F)

Vector = tuple[float, float, float]

ORIGIN_LAT = 47.3977
ORIGIN_LON = 8.5456
ALTITUDE_M = 30.0

# SurveyComplexItem::EntryLocation
ENTRY_TOP_LEFT = 0
ENTRY_TOP_RIGHT = 1
ENTRY_BOTTOM_LEFT = 2
ENTRY_BOTTOM_RIGHT = 3

# Change 5: closer than this to a polygon edge, a lane makes Survey drop or add it; the polygon is then widened by
# LANE_EDGE_WIDTH_NUDGE_M, which moves the lanes between the edges
LANE_EDGE_MARGIN_MIN_M = 0.001
LANE_EDGE_WIDTH_NUDGE_M = 0.5

# Change 7: the lead-in waypoint is this far ahead of Survey's first waypoint, along +heading
# (TagGridPath::LEAD_IN_AHEAD_M), and the lead-out this far back from Survey's last waypoint, along -heading
# (TagGridPath::LEAD_OUT_BACK_M)
LEAD_IN_AHEAD_M = 10.0
LEAD_OUT_BACK_M = 10.0

# QGeoCoordinate's sphere (qgeocoordinate_EARTH_MEAN_RADIUS), which Survey uses for its turnarounds
QT_EARTH_MEAN_RADIUS_M = 6371007.2


@dataclass(frozen=True)
class Case:
    name: str
    heading_deg: float
    side: str  # "Left" or "Right"
    width_m: float = 100.0
    depth_m: float = 100.0
    spacing_m: float = 20.0
    speed_ms: float = 6.0
    turnaround_m: float = 15.0
    alternate: bool = True
    direction: str = "Across"  # Change 9: "Along" or "Across" the heading

    @property
    def along(self) -> bool:
        return self.direction == "Along"


CASES = [
    Case("psi000_left", 0.0, "Left"),
    Case("psi090_right", 90.0, "Right"),
    Case("psi225_left", 225.0, "Left"),
    Case(
        "psi037.5_left_w120_d125_s25_v5",
        37.5,
        "Left",
        width_m=120.0,
        depth_m=125.0,
        spacing_m=25.0,
        speed_ms=5.0,
    ),
    Case("psi300_right_no_alternate", 300.0, "Right", alternate=False),
    # Change 9: lanes along the heading, the new default
    Case("along_psi000_left", 0.0, "Left", direction="Along"),
    Case("along_psi142_right", 142.0, "Right", direction="Along"),
    Case(
        "along_psi225_left_w140_d85_no_alternate",
        225.0,
        "Left",
        width_m=140.0,
        depth_m=85.0,
        alternate=False,
        direction="Along",
    ),
    Case(
        "along_psi300_right_w75_s25_v5",
        300.0,
        "Right",
        width_m=75.0,
        spacing_m=25.0,
        speed_ms=5.0,
        direction="Along",
    ),
]


def geodetic_to_ecef(lat: float, lon: float) -> Vector:
    """WGS84, at height 0: QGC converts survey coordinates without altitude, as height 0."""
    lat_rad = math.radians(lat)
    lon_rad = math.radians(lon)
    n = WGS84_A_M / math.sqrt(1.0 - WGS84_E2 * math.sin(lat_rad) ** 2)
    return (
        n * math.cos(lat_rad) * math.cos(lon_rad),
        n * math.cos(lat_rad) * math.sin(lon_rad),
        n * (1.0 - WGS84_E2) * math.sin(lat_rad),
    )


def enu_axes(lat: float, lon: float) -> tuple[Vector, Vector, Vector]:
    """East, north and up unit vectors (ECEF) of the local tangent plane at lat/lon."""
    lat_rad = math.radians(lat)
    lon_rad = math.radians(lon)
    east = (-math.sin(lon_rad), math.cos(lon_rad), 0.0)
    north = (
        -math.sin(lat_rad) * math.cos(lon_rad),
        -math.sin(lat_rad) * math.sin(lon_rad),
        math.cos(lat_rad),
    )
    up = (
        math.cos(lat_rad) * math.cos(lon_rad),
        math.cos(lat_rad) * math.sin(lon_rad),
        math.sin(lat_rad),
    )
    return east, north, up


def dot(a: Vector, b: Vector) -> float:
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def to_plane(origin: tuple[float, float], point: tuple[float, float]) -> tuple[float, float]:
    """convertGeoToNed: (east, north) of a point in the local plane at origin."""
    o = geodetic_to_ecef(*origin)
    p = geodetic_to_ecef(*point)
    d = (p[0] - o[0], p[1] - o[1], p[2] - o[2])
    east, north, _ = enu_axes(*origin)
    return dot(d, east), dot(d, north)


def plane_to_plane(
    from_origin: tuple[float, float],
    east_north: tuple[float, float],
    to_origin: tuple[float, float],
) -> tuple[float, float]:
    """A point of one local plane (up 0), as (east, north) in another: both are rigid frames of the same ECEF."""
    f = geodetic_to_ecef(*from_origin)
    f_east, f_north, _ = enu_axes(*from_origin)
    p = tuple(f[i] + east_north[0] * f_east[i] + east_north[1] * f_north[i] for i in range(3))
    t = geodetic_to_ecef(*to_origin)
    t_east, t_north, _ = enu_axes(*to_origin)
    d = (p[0] - t[0], p[1] - t[1], p[2] - t[2])
    return dot(d, t_east), dot(d, t_north)


def ecef_to_geodetic(p: Vector) -> tuple[float, float]:
    """WGS84 latitude and longitude of an ECEF point (iterated to well below a micrometre)."""
    lon = math.atan2(p[1], p[0])
    r = math.hypot(p[0], p[1])
    lat = math.atan2(p[2], r * (1.0 - WGS84_E2))
    for _ in range(10):
        n = WGS84_A_M / math.sqrt(1.0 - WGS84_E2 * math.sin(lat) ** 2)
        height = r / math.cos(lat) - n
        lat = math.atan2(p[2], r * (1.0 - WGS84_E2 * n / (n + height)))
    return math.degrees(lat), math.degrees(lon)


def plane_to_coordinate(
    origin: tuple[float, float], east_north: tuple[float, float]
) -> tuple[float, float]:
    """convertNedToGeo, up 0: a point of the local plane at origin to latitude and longitude."""
    o = geodetic_to_ecef(*origin)
    o_east, o_north, _ = enu_axes(*origin)
    return ecef_to_geodetic(
        tuple(o[i] + east_north[0] * o_east[i] + east_north[1] * o_north[i] for i in range(3))
    )


def qt_azimuth_deg(a: tuple[float, float], b: tuple[float, float]) -> float:
    """QGeoCoordinate::azimuthTo (sphere)."""
    dlon = math.radians(b[1] - a[1])
    lat1 = math.radians(a[0])
    lat2 = math.radians(b[0])
    y = math.sin(dlon) * math.cos(lat2)
    x = math.cos(lat1) * math.sin(lat2) - math.sin(lat1) * math.cos(lat2) * math.cos(dlon)
    azimuth = math.degrees(math.atan2(y, x)) + 360.0
    whole = math.floor(azimuth)
    return (int(whole + 360) % 360) + (azimuth - whole)


def qt_at_distance_and_azimuth(
    a: tuple[float, float], distance_m: float, azimuth_deg: float
) -> tuple[float, float]:
    """QGeoCoordinate::atDistanceAndAzimuth (sphere)."""
    lat = math.radians(a[0])
    lon = math.radians(a[1])
    azimuth = math.radians(azimuth_deg)
    ratio = distance_m / QT_EARTH_MEAN_RADIUS_M
    result_lat = math.asin(
        math.sin(lat) * math.cos(ratio) + math.cos(lat) * math.sin(ratio) * math.cos(azimuth)
    )
    result_lon = lon + math.atan2(
        math.sin(azimuth) * math.sin(ratio) * math.cos(lat),
        math.cos(ratio) - math.sin(lat) * math.sin(result_lat),
    )
    return math.degrees(result_lat), math.degrees(result_lon)


def coordinate_to_cell(heading_deg: float, coordinate: tuple[float, float]) -> tuple[float, float]:
    """Spec §4, the inverse of cell_to_coordinate: (x right, y forward) in the local plane at the origin."""
    east, north = to_plane((ORIGIN_LAT, ORIGIN_LON), coordinate)
    psi = math.radians(heading_deg)
    x = -north * math.sin(psi) + east * math.cos(psi)
    y = north * math.cos(psi) + east * math.sin(psi)
    return x, y


def cell_to_coordinate(heading_deg: float, x: float, y: float) -> tuple[float, float]:
    """Spec §4: +y forward along ψ, +x right, in the local plane at the origin (QGCGeo::convertNedToGeo, up 0)."""
    psi = math.radians(heading_deg)
    north = y * math.cos(psi) - x * math.sin(psi)
    east = y * math.sin(psi) + x * math.cos(psi)
    return plane_to_coordinate((ORIGIN_LAT, ORIGIN_LON), (east, north))


def grid_angle_deg(heading_deg: float) -> float:
    """Spec §14: lanes across the heading, ψ + 90, in [0, 360)."""
    return math.fmod(heading_deg + 90.0, 360.0)


def survey_grid_angle_deg(case: Case) -> float:
    """Change 5: the bearing of the (unshifted) polygon's first edge, in Survey's local plane at its first vertex.
    Across the heading that's the front edge, front-left to front-right: ψ + 90 within ~0.1°. Along it (Change 9),
    the right edge, near to far: ψ within ~0.1°. Lanes along it are parallel to the polygon's edges beside them."""
    corners = cell_polygon(case)
    east, north = to_plane(corners[0], corners[1])
    return math.fmod(math.fmod(math.degrees(math.atan2(east, north)), 360.0) + 360.0, 360.0)


def entry_location(case: Case) -> int:
    """The near corner on the start side, in Survey's terms (SurveyComplexItem::_rebuildTransectsPhase1...).

    Survey clamps the angle once (> 90 → -180). Its sweep lines run along bearing c and are generated in order towards
    bearing c + 90, and each transect keeps its sweep line's direction (QGCPlanarGeometry::intersectLines). So:
    - c = ψ + 90 (grid angle ≤ 90): lanes are generated back to front, and the front lane needs the transects reversed;
      each transect runs left → right;
    - c = ψ - 90 (grid angle > 90): front to back already; each transect runs right → left;
    - the start side's end must come first, so the points are reversed when the transect starts on the other side.
    TopLeft = neither, TopRight = transects reversed, BottomLeft = points reversed, BottomRight = both.
    """
    if case.along:
        return entry_location_along(case)
    reverse_transects = survey_grid_angle_deg(case) <= 90.0
    left_to_right = reverse_transects
    reverse_points = left_to_right != (case.side == "Left")
    if reverse_transects and reverse_points:
        return ENTRY_BOTTOM_RIGHT
    if reverse_transects:
        return ENTRY_TOP_RIGHT
    if reverse_points:
        return ENTRY_BOTTOM_LEFT
    return ENTRY_TOP_LEFT


def entry_location_along(case: Case) -> int:
    """Change 9: the near end of the lane on the start-side edge, in Survey's terms.

    The sweep lines run along bearing c and are generated in order towards bearing c + 90 (c = ψ when the grid angle
    is at most 90, otherwise ψ - 180), and each transect keeps its sweep line's direction
    (QGCPlanarGeometry::intersectLines). For c = ψ the lanes are generated left -> right and each runs near -> far;
    for c = ψ - 180, right -> left and far -> near. The points are reversed when a transect runs far -> near (near end
    first), and the transects when that order doesn't start on the start side.
    """
    left_to_right = survey_grid_angle_deg(case) <= 90.0
    reverse_transects = left_to_right != (case.side == "Left")
    reverse_points = not left_to_right
    if reverse_points:
        return ENTRY_BOTTOM_RIGHT if reverse_transects else ENTRY_BOTTOM_LEFT
    return ENTRY_TOP_RIGHT if reverse_transects else ENTRY_TOP_LEFT


def lane_span(case: Case) -> float:
    """The lanes' span across them: D across the heading, W along it (Change 9)."""
    return case.width_m if case.along else case.depth_m


def cell_polygon(
    case: Case, y_shift_m: float = 0.0, extra_width_m: float = 0.0
) -> list[tuple[float, float]]:
    """Change 1: x in [-W/2, W/2], y in [-s/2, D + s/2]; Change 5: moved y_shift_m along y and, at a lane-on-edge
    tie, extra_width_m wider. Front-left, front-right, back-right, back-left.

    Change 9, lanes along the heading: x in [-W/2 - s/2, W/2 + s/2] moved y_shift_m along x (across the lanes), and
    y in [t, t + D + extra_width_m] (the near turnarounds end on the tap row, and the tie nudge lengthens the far end).
    Near-right, far-right, far-left, near-left, so the first edge runs along the lanes."""
    if case.along:
        left = -case.width_m / 2.0 - case.spacing_m / 2.0 + y_shift_m
        right = case.width_m / 2.0 + case.spacing_m / 2.0 + y_shift_m
        near = case.turnaround_m
        far = case.turnaround_m + case.depth_m + extra_width_m
        corners = [(right, near), (right, far), (left, far), (left, near)]
        return [cell_to_coordinate(case.heading_deg, x, y) for x, y in corners]
    half_width = (case.width_m + extra_width_m) / 2.0
    front = -case.spacing_m / 2.0 + y_shift_m
    back = case.depth_m + case.spacing_m / 2.0 + y_shift_m
    corners = [(-half_width, front), (half_width, front), (half_width, back), (-half_width, back)]
    return [cell_to_coordinate(case.heading_deg, x, y) for x, y in corners]


Point = tuple[float, float]


def survey_plane_polygon(corners: list[tuple[float, float]]) -> list[Point]:
    """The polygon as Survey converts it: (east, north) in the local plane at its first vertex."""
    return [(0.0, 0.0)] + [to_plane(corners[0], corner) for corner in corners[1:]]


def survey_sweep_lines(case: Case, corners: list[tuple[float, float]]) -> list[tuple[Point, Point]]:
    """Survey's sweep lines for this polygon, in its local plane at the first vertex.

    SurveyComplexItem::_rebuildTransectsPhase1WorkerSinglePolygon: the polygon's bounding rect; lines at
    x = centre.x - 0.75 * diagonal + i * s (i = 0, 1, ... while below centre.x + 0.75 * diagonal), spanning
    y = centre.y -/+ 0.75 * diagonal, all rotated about the centre by the clamped grid angle with _rotatePoint.
    """
    points = survey_plane_polygon(corners)
    xs = [p[0] for p in points]
    ys = [p[1] for p in points]
    centre = ((min(xs) + max(xs)) / 2.0, (min(ys) + max(ys)) / 2.0)
    diagonal = math.hypot(max(xs) - min(xs), max(ys) - min(ys))
    half_width = diagonal * 1.5 / 2.0

    angle = survey_grid_angle_deg(case)
    if angle > 90.0:
        angle -= 180.0
    elif angle < -90.0:
        angle += 180.0
    radians = math.radians(-angle)

    def rotate(dx: float, dy: float) -> Point:
        return (
            centre[0] + dx * math.cos(radians) - dy * math.sin(radians),
            centre[1] + dx * math.sin(radians) + dy * math.cos(radians),
        )

    lines = []
    i = 0
    while centre[0] - half_width + i * case.spacing_m < centre[0] + half_width:
        dx = -half_width + i * case.spacing_m
        lines.append((rotate(dx, -half_width), rotate(dx, half_width)))
        i += 1
    return lines


def survey_lane_offsets(case: Case, corners: list[tuple[float, float]]) -> list[float]:
    """Survey's sweep lines for this polygon, each as its offset from lane 0's row, in ground metres (the local plane
    at the origin): across the heading, its distance forward of the origin; along it (Change 9), its distance right
    of the left edge, x + W/2. Each line's middle point is taken: it's near the cell's centre, where the lane
    crosses."""
    psi = math.radians(case.heading_deg)
    offsets = []
    for start, end in survey_sweep_lines(case, corners):
        middle = ((start[0] + end[0]) / 2.0, (start[1] + end[1]) / 2.0)
        east, north = plane_to_plane(corners[0], middle, (ORIGIN_LAT, ORIGIN_LON))
        if case.along:
            offsets.append(-north * math.sin(psi) + east * math.cos(psi) + case.width_m / 2.0)
        else:
            offsets.append(north * math.cos(psi) + east * math.sin(psi))
    return offsets


def nearest_lane(case: Case, extra_width_m: float) -> float:
    return min(survey_lane_offsets(case, cell_polygon(case, 0.0, extra_width_m)), key=abs)


def extra_width(case: Case) -> float:
    """Change 5: after the shift, the lanes are s/2 -/+ the nearest lane's offset from the front and back edges. Too
    close to an edge, the polygon is widened."""
    margin = case.spacing_m / 2.0 - abs(nearest_lane(case, 0.0))
    return LANE_EDGE_WIDTH_NUDGE_M if margin < LANE_EDGE_MARGIN_MIN_M else 0.0


def polygon_shift(case: Case) -> float:
    """Change 5: Survey's lanes move with the polygon, so it's moved by minus the offset of the lane nearest the origin
    in the Change 1 polygon. That lane is then on y = 0 and lane k on y = k * s."""
    return -nearest_lane(case, extra_width(case))


def polygon(case: Case) -> list[list[float]]:
    return [list(corner) for corner in cell_polygon(case, polygon_shift(case), extra_width(case))]


def line_intersection(a: tuple[Point, Point], b: tuple[Point, Point]) -> Point:
    """Where two (unbounded) lines cross."""
    (x1, y1), (x2, y2) = a
    (x3, y3), (x4, y4) = b
    denominator = (x1 - x2) * (y3 - y4) - (y1 - y2) * (x3 - x4)
    t = ((x1 - x3) * (y3 - y4) - (y1 - y3) * (x3 - x4)) / denominator
    return x1 + t * (x2 - x1), y1 + t * (y2 - y1)


def lane_count(case: Case) -> int:
    """Change 5: D/s + 1 lanes, lane k on y = k * s (every case here has a whole number of lanes). Change 9, along the
    heading: W/s + 1 lanes, lane k on x = -W/2 + k * s, an even count."""
    lanes = lane_span(case) / case.spacing_m
    assert abs(lanes - round(lanes)) < 1e-9, case.name
    assert not case.along or round(lanes) % 2 == 1, case.name
    return round(lanes) + 1


def flight_order(case: Case) -> list[int]:
    """The lanes (k, from the origin forward; along the heading, from the start side) in the order flown. Spec §14: with alternate transects, out on
    0, 2, 4, ... and back on the ones in between, ..., 3, 1; otherwise in order."""
    lanes = list(range(lane_count(case)))
    if not case.alternate:
        return lanes
    return lanes[0::2] + lanes[1::2][::-1]


def survey_waypoint(
    case: Case, lane: int, flown_from_start_side: bool, end: str
) -> tuple[float, float]:
    """Survey's first ("first") or last ("last") waypoint on one lane, flown from or towards the start side.

    Survey intersects the lane's sweep line with the polygon's side edges (front-left -> back-left on the left,
    front-right -> back-right on the right) and converts both ends with convertNedToGeo. With a turnaround, each end is
    moved outward by the turnaround distance along the transect, on QGeoCoordinate's sphere (SurveyComplexItem:
    transect[0].atDistanceAndAzimuth(-turnaround, transect[0].azimuthTo(transect[1])) at the entry, and
    transect.last().atDistanceAndAzimuth(-turnaround, transect.last().azimuthTo(transect[n - 2])) at the exit).
    """
    corners = cell_polygon(case, polygon_shift(case), extra_width(case))
    offsets = survey_lane_offsets(case, corners)
    # Along the heading the offsets run from the left edge: lane k from the start side
    from_left = lane if (not case.along or case.side == "Left") else lane_count(case) - 1 - lane
    row = from_left * case.spacing_m
    sweep_line = survey_sweep_lines(case, corners)[
        min(range(len(offsets)), key=lambda i: abs(offsets[i] - row))
    ]
    points = survey_plane_polygon(corners)
    if case.along:
        # Change 9: every lane is entered first from the near end (the tap row) and runs to the far end
        start_edge, other_edge = (points[3], points[0]), (points[1], points[2])
    else:
        left_edge = (points[0], points[3])
        right_edge = (points[1], points[2])
        start_edge, other_edge = (
            (left_edge, right_edge) if case.side == "Left" else (right_edge, left_edge)
        )
    entry_edge, exit_edge = (
        (start_edge, other_edge) if flown_from_start_side else (other_edge, start_edge)
    )
    entry = plane_to_coordinate(corners[0], line_intersection(sweep_line, entry_edge))
    exit_point = plane_to_coordinate(corners[0], line_intersection(sweep_line, exit_edge))
    if end == "first":
        point, toward = entry, exit_point
    else:
        point, toward = exit_point, entry
    if case.turnaround_m <= 0.0:
        return point
    return qt_at_distance_and_azimuth(point, -case.turnaround_m, qt_azimuth_deg(point, toward))


def survey_first_waypoint(case: Case) -> tuple[float, float]:
    """Survey's first waypoint: its first transect is the lane on y = 0 (Change 5), flown from the start side. Along
    the heading (Change 9): the near turnaround of the lane on the start-side edge."""
    return survey_waypoint(case, flight_order(case)[0], True, "first")


def survey_last_waypoint(case: Case) -> tuple[float, float]:
    """Survey's last waypoint: the end of the last lane flown. Spec §14's lawnmower: every lane is flown the other way
    from the one before, so the i-th lane flown (from 0) starts on the start side when i is even."""
    order = flight_order(case)
    return survey_waypoint(case, order[-1], (len(order) - 1) % 2 == 0, "last")


def lead_in(case: Case) -> tuple[float, float]:
    """Change 7: LEAD_IN_AHEAD_M straight ahead of Survey's first waypoint, along +heading, in the §4 cell frame.
    Change 8: never beyond the far row, y = min(y_first + LEAD_IN_AHEAD_M, D)."""
    x, y = coordinate_to_cell(case.heading_deg, survey_first_waypoint(case))
    return cell_to_coordinate(case.heading_deg, x, min(y + LEAD_IN_AHEAD_M, case.depth_m))


def lead_out(case: Case) -> tuple[float, float]:
    """Change 7: LEAD_OUT_BACK_M back from Survey's last waypoint, along -heading, in the §4 cell frame.
    Change 8: never behind the start row, y = max(y_last - LEAD_OUT_BACK_M, 0)."""
    x, y = coordinate_to_cell(case.heading_deg, survey_last_waypoint(case))
    return cell_to_coordinate(case.heading_deg, x, max(y - LEAD_OUT_BACK_M, 0.0))


def waypoint(do_jump_id: int, coordinate: tuple[float, float]) -> dict:
    """A NAV_WAYPOINT at the survey's relative altitude."""
    return {
        "type": "SimpleItem",
        "autoContinue": True,
        "command": 16,
        "doJumpId": do_jump_id,
        "frame": 3,
        "AltitudeMode": 1,
        "Altitude": ALTITUDE_M,
        "AMSLAltAboveTerrain": None,
        "params": [0, 0, 0, None, coordinate[0], coordinate[1], ALTITUDE_M],
    }


def plan(case: Case) -> dict:
    expected = {
        "laneDirection": case.direction,
        "headingDeg": case.heading_deg,
        "startSide": case.side,
        "widthM": case.width_m,
        "depthM": case.depth_m,
        "spacingM": case.spacing_m,
        "speedMS": case.speed_ms,
        "turnaroundM": case.turnaround_m,
        "alternateTransects": case.alternate,
        "altitudeM": ALTITUDE_M,
        "originLat": ORIGIN_LAT,
        "originLon": ORIGIN_LON,
        "polygonShiftM": round(polygon_shift(case), 6),
        "polygonExtraWidthM": extra_width(case),
        "laneCount": lane_count(case),
    }
    if not case.along:
        expected["leadInAheadM"] = LEAD_IN_AHEAD_M
        expected["leadOutBackM"] = LEAD_OUT_BACK_M
    survey = {
        "type": "ComplexItem",
        "complexItemType": "survey",
        "version": 5,
        "angle": survey_grid_angle_deg(case),
        "entryLocation": entry_location(case),
        "flyAlternateTransects": case.alternate,
        "splitConcavePolygons": False,
        "polygon": polygon(case),
        "TransectStyleComplexItem": {
            "version": 2,
            "TurnAroundDistance": case.turnaround_m,
            "CameraTriggerInTurnAround": True,
            "HoverAndCapture": False,
            "Refly90Degrees": False,
            "CameraShots": 0,
            "CameraCalc": {
                "version": 2,
                "CameraName": "Manual (no camera specs)",
                "DistanceMode": 1,
                "DistanceToSurface": ALTITUDE_M,
                "AdjustedFootprintSide": case.spacing_m,
                "AdjustedFootprintFrontal": 0,
            },
            "VisualTransectPoints": [],
            "Items": [],
        },
    }
    items = [
        # Mission start: QGC adds the survey camera mode when a survey is inserted, then the flight speed
        {
            "type": "SimpleItem",
            "autoContinue": True,
            "command": 530,
            "doJumpId": 1,
            "frame": 2,
            "params": [0, 2, None, None, None, None, None],
        },
        {
            "type": "SimpleItem",
            "autoContinue": True,
            "command": 178,
            "doJumpId": 2,
            "frame": 2,
            "params": [1, case.speed_ms, -1, 0, 0, 0, 0],
        },
    ]
    if case.along:
        # Change 9: Survey, then straight back to the Grid tap point along the tap row
        items += [survey, waypoint(3, (ORIGIN_LAT, ORIGIN_LON))]
    else:
        items += [
            # Changes 6 and 7: the lead-in, the first waypoint flown, at the survey's relative altitude
            waypoint(3, lead_in(case)),
            survey,
            # Change 7: the lead-out, after Survey's items
            waypoint(4, lead_out(case)),
            # Back to the Grid tap point, relative altitude, then the mission ends (no RTL)
            waypoint(5, (ORIGIN_LAT, ORIGIN_LON)),
        ]
    return {
        "fileType": "Plan",
        "version": 1,
        "groundStation": "QGroundControl",
        "comment": "Auto Grid acceptance reference, written from the spec by make_autogrid_refs.py. "
        "Expected grid in autoGridExpected; polygonShiftM is how far the polygon is moved across the lanes "
        "to put Survey's lanes on their rows (Change 5); across the heading the first waypoint is the lead-in, "
        "leadInAheadM ahead of Survey's first waypoint, and the one after the survey the lead-out, leadOutBackM back "
        "from Survey's last waypoint (Changes 6 and 7). Along the heading (Change 9) neither is there.",
        "autoGridExpected": expected,
        "mission": {
            "version": 2,
            "firmwareType": 12,
            "vehicleType": 2,
            "cruiseSpeed": 15,
            "hoverSpeed": 5,
            "globalPlanAltitudeMode": 1,
            "plannedHomePosition": [ORIGIN_LAT, ORIGIN_LON, 0],
            "items": items,
        },
        "geoFence": {"version": 2, "polygons": [], "circles": []},
        "rallyPoints": {"version": 2, "points": []},
    }


def main() -> None:
    directory = Path(__file__).resolve().parent
    for case in CASES:
        if extra_width(case) != 0.0:
            # The widened polygon lengthens Survey's lanes, which TagGridItem's own lanes aren't
            raise SystemExit(
                f"{case.name}: a lane on a polygon edge. Choose another size or heading."
            )
        path = directory / f"{case.name}.plan"
        path.write_text(json.dumps(plan(case), indent=4) + "\n", encoding="utf-8")
        print(path.name)


if __name__ == "__main__":
    main()
