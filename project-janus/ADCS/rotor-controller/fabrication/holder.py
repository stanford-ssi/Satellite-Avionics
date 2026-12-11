"""Printable holder that carries one board on a LumenPnP staging plate for either face.

Run with Python 3, NumPy and SciPy; the drawing also needs Matplotlib:
    python holder.py Finertia-Mk1.2-holder.stl --drawing Finertia-Mk1.2-holder.pdf
With KiCad's Python, the holder can also be compared with the board file:
    python holder.py Finertia-Mk1.2-holder.stl --board ../Rotor.kicad_pcb

The board rests on four supports under the bare lands of its M2 mounting holes, the only
places where neither face carries a part. A wall round the outline locates it. Two of the
supports, on one diagonal, have a pilot hole for an M2 screw that clamps the board through
its own mounting hole. Each support is narrow just below the board, where the parts of the
lower face hang, and widens into a foot that fills the corner below them. The holder is
fixed with two screws to holes of the plate's grid that are 60 mm apart in one row; the
plate hole between them lies under the board centre.

Coordinates are millimetres from the board centre, X to the right and Y toward the edge
with J2 for both faces; the arrows recessed in the two ears point that way. With that
edge on the arrow side, the two clamp screws are the pair farthest from the fiducials of
the face that is up. Z is the height above the staging plate.

Every surface is horizontal or vertical and every height is a multiple of 0.2 mm, so the
part prints as modelled, floor down, in 0.2 mm layers without supports.
"""
import argparse
import math
import struct

import numpy as np
from scipy.spatial import Delaunay

# Board: Rotor.kicad_pcb, Mk 1.2
BOARD = 26.0        # outline, a square
BOARD_R = 1.5       # corner radius of the outline
BOARD_T = 1.6       # thickness as ordered
HOLE = 10.607       # each M2 mounting hole from the board centre, on both axes
LAND_R = 1.9        # radius of the bare land round each hole, on both faces

# Machine. Opulo, Design for LumenPnP, "Mounting Requirements": the top of the board lies
# 10 mm above the staging plate. Hole grid from src/CSM/build-plate.FCStd in
# opulo-inc/lumenpnp (main, read 2026-12-08): rows 15 mm apart, holes 30 mm apart in a row,
# alternate rows shifted 15 mm; 3.3 mm holes, tapped M4 in the steel plate of v4.2 by its
# release notes. M3 screws and nuts are assumed for earlier plates.
TOP = 10.0
ROW_PITCH = 30.0
PLATE_SCREW = 4.5   # hole in each ear: clears M4, or takes M3 with a washer

# Holder
GAP = 0.35          # between the board outline and the wall, each side
WALL = 2.5          # wall thickness
WALL_BELOW = 0.2    # wall top below the top of the board
FLOOR = 1.2         # floor under the board
EAR = 3.0           # thickness of the ears that take the plate screws
EAR_END = 6.0       # from a plate-screw centre to the end of the ear
ARROW = 0.6         # depth of the arrows recessed in the ears
SUPPORT_R = 1.7     # half-width of a support; the nearest part body is 2.41 mm from a hole centre
SUPPORT_REACH = 3.4 # how far a support runs from the hole centre toward the corner, into the wall
FOOT_R = 2.3        # the foot of a support reaches this far from the hole centre toward the board
FOOT_BELOW = 2.0    # the foot starts this far below the board; the tallest part above one is 1.45 mm
PILOT = 1.7         # pilot hole for an M2 screw driven into the plastic
NOTCH = 12.0        # width of the finger notch in the east and west walls
NOTCH_BELOW = 2.0   # notch floor below the underside of the board
LEAD_IN = 0.4       # the wall opening widens by this much, in two steps, over its top 0.4 mm
CLEAR = 0.5         # least distance in plan between a support and a pad or part body; more than GAP

CHORD = 0.25        # longest chord used for an arc

UNDERSIDE = TOP - BOARD_T
WALL_TOP = TOP - WALL_BELOW
HALF = BOARD / 2 + GAP + WALL                # half-width of the block round the board
LEVELS = sorted({round(z, 6) for z in (0.0, FLOOR, EAR - ARROW, EAR, UNDERSIDE - FOOT_BELOW, UNDERSIDE - NOTCH_BELOW,
                                       UNDERSIDE, WALL_TOP - LEAD_IN, WALL_TOP - LEAD_IN / 2, WALL_TOP)})
CLAMP_CORNERS = ((1, 1), (-1, -1))           # the supports with a pilot hole


def arc(cx, cy, r, a0, a1):
    n = max(6, int(math.ceil(abs(a1 - a0) * r / CHORD)))
    t = np.linspace(a0, a1, n + 1)
    return np.column_stack([cx + r * np.cos(t), cy + r * np.sin(t)])


def rounded_rect(w, h, r):
    """Counter-clockwise outline centred on the origin."""
    x, y = w / 2 - r, h / 2 - r
    q = math.pi / 2
    return np.vstack([arc(x, y, r, 0, q), arc(-x, y, r, q, 2 * q), arc(-x, -y, r, 2 * q, 3 * q), arc(x, -y, r, 3 * q, 4 * q)])


def circle(cx, cy, r):
    return arc(cx, cy, r, 0, 2 * math.pi)[:-1]


def capsule(p0, p1, r):
    a = math.atan2(p1[1] - p0[1], p1[0] - p0[0])
    return np.vstack([arc(p1[0], p1[1], r, a - math.pi / 2, a + math.pi / 2), arc(p0[0], p0[1], r, a + math.pi / 2, a + 3 * math.pi / 2)])


def corner_block(sx, sy, f, far=4.0):
    """The corner beyond a hole, out into the wall, with a round face of radius f toward the board."""
    local = np.vstack([[[-f, far]], arc(0, 0, f, math.pi, 1.5 * math.pi), [[far, -f], [far, far]]])
    return np.column_stack([sx * (HOLE + local[:, 0]), sy * (HOLE + local[:, 1])])


def pocket(extra=0.0):
    side = BOARD + 2 * (GAP + extra)
    return rounded_rect(side, side, BOARD_R + GAP + extra)


def shapes():
    """Named outlines; each name maps to a list of closed polygons."""
    s2 = math.sqrt(0.5)
    supports, feet, pilots = [], [], []
    for sx in (1, -1):
        for sy in (1, -1):
            c = (sx * HOLE, sy * HOLE)
            feet.append(corner_block(sx, sy, FOOT_R))
            supports.append(capsule(c, (c[0] + sx * s2 * SUPPORT_REACH, c[1] + sy * s2 * SUPPORT_REACH), SUPPORT_R))
            if (sx, sy) in CLAMP_CORNERS:
                pilots.append(circle(c[0], c[1], PILOT / 2))
    ear_mid = (HALF + ROW_PITCH - PLATE_SCREW) / 2
    arrow = np.array([[-2.0, -2.5], [2.0, -2.5], [0.0, 2.5]])
    return {
        "base": [rounded_rect(2 * (ROW_PITCH + EAR_END), 2 * HALF, 3.0)],
        "block": [rounded_rect(2 * HALF, 2 * HALF, BOARD_R + GAP + WALL)],
        "pocket": [pocket()],
        "pocket1": [pocket(LEAD_IN / 2)],
        "pocket2": [pocket(LEAD_IN)],
        "screw": [circle(-ROW_PITCH, 0, PLATE_SCREW / 2), circle(ROW_PITCH, 0, PLATE_SCREW / 2)],
        "pilot": pilots,
        "support": supports,
        "foot": feet,
        "notch": [np.array([[sx * 12.0, -NOTCH / 2], [sx * (HALF + 1.5), -NOTCH / 2], [sx * (HALF + 1.5), NOTCH / 2], [sx * 12.0, NOTCH / 2]]) for sx in (1, -1)],
        "arrow": [arrow + (ear_mid, 0), arrow + (-ear_mid, 0)],
    }


def solid(m):
    """Where the holder is solid in each layer between consecutive LEVELS; m maps a shape name to a mask."""
    feet, posts = m["foot"] & m["block"], m["support"] & m["block"]
    layers = []
    for z in (np.array(LEVELS[:-1]) + np.array(LEVELS[1:])) / 2:
        if z < FLOOR:
            here = m["base"]
        elif z < EAR:                                    # ears, the foot of the wall and the feet of the supports
            here = (m["base"] & ~m["pocket"]) | feet
            if z > EAR - ARROW:
                here = here & ~m["arrow"]
        else:                                            # wall, with the supports inside it
            opening = m["pocket"] if z < WALL_TOP - LEAD_IN else m["pocket1"] if z < WALL_TOP - LEAD_IN / 2 else m["pocket2"]
            here = m["block"] & ~opening
            if z > UNDERSIDE - NOTCH_BELOW:
                here = here & ~m["notch"]
            if z < UNDERSIDE - FOOT_BELOW:
                here = here | feet
            if z < UNDERSIDE:
                here = here | posts
        layers.append(here & ~m["screw"] & ~m["pilot"])
    return layers


def inside(polys, pts):
    """Even-odd test of points against a list of polygons, taken as their union."""
    out = np.zeros(len(pts), bool)
    x, y = pts[:, 0], pts[:, 1]
    for poly in polys:
        hit = np.zeros(len(pts), bool)
        x0, y0 = poly[-1]
        for x1, y1 in poly:
            if y0 != y1:
                cross = ((y0 > y) != (y1 > y)) & (x < x0 + (y - y0) * (x1 - x0) / (y1 - y0))
                hit ^= cross
            x0, y0 = x1, y1
        out |= hit
    return out


def masks(pts):
    return {name: inside(polys, pts) for name, polys in shapes().items()}


def triangulate():
    """A triangulation of the plane in which every outline is made of triangle edges."""
    polys = [p for group in shapes().values() for p in group]
    raw = np.vstack(polys)
    ends, index = np.unique(np.round(raw, 7), axis=0, return_inverse=True)
    index = index.ravel()
    segs, at = [], 0
    for p in polys:
        ids = index[at:at + len(p)]
        segs += [(ids[k], ids[(k + 1) % len(p)]) for k in range(len(p))]
        at += len(p)
    segs = np.array([s for s in segs if s[0] != s[1]])

    # points where two outlines cross
    p, r = ends[segs[:, 0]], ends[segs[:, 1]] - ends[segs[:, 0]]
    den = r[:, None, 0] * r[None, :, 1] - r[:, None, 1] * r[None, :, 0]
    d = p[None, :, :] - p[:, None, :]
    with np.errstate(divide="ignore", invalid="ignore"):
        t = (d[..., 0] * r[None, :, 1] - d[..., 1] * r[None, :, 0]) / den
        u = (d[..., 0] * r[:, None, 1] - d[..., 1] * r[:, None, 0]) / den
    eps = 1e-9
    i, j = np.nonzero((np.abs(den) > 1e-12) & (t > eps) & (t < 1 - eps) & (u > eps) & (u < 1 - eps))
    crossings = p[i] + t[i, j][:, None] * r[i]
    pts = np.unique(np.round(np.vstack([ends, crossings]), 7), axis=0)

    # cut every outline segment at each point that lies on it
    edges = set()
    for a0, b0 in zip(ends[segs[:, 0]], ends[segs[:, 1]]):
        ab = b0 - a0
        length2 = ab @ ab
        s = ((pts[:, 0] - a0[0]) * ab[0] + (pts[:, 1] - a0[1]) * ab[1]) / length2
        off = np.abs((pts[:, 0] - a0[0]) * ab[1] - (pts[:, 1] - a0[1]) * ab[0]) / math.sqrt(length2)
        on = np.nonzero((off < 1e-6) & (s > -1e-9) & (s < 1 + 1e-9))[0]
        on = on[np.argsort(s[on])]
        edges.update((min(m, n), max(m, n)) for m, n in zip(on[:-1].tolist(), on[1:].tolist()) if m != n)

    # add midpoints until every outline segment is an edge of the Delaunay triangulation
    for _ in range(60):
        tri = Delaunay(pts)
        if len(tri.coplanar):
            raise SystemExit("triangulation dropped a point")
        t3 = tri.simplices
        have = set()
        for k in range(3):
            lo, hi = np.minimum(t3[:, k], t3[:, k - 1]), np.maximum(t3[:, k], t3[:, k - 1])
            have.update(zip(lo.tolist(), hi.tolist()))
        missing = [e for e in edges if e not in have]
        if not missing:
            break
        new = []
        for m, n in missing:
            edges.discard((m, n))
            k = len(pts) + len(new)
            new.append((pts[m] + pts[n]) / 2)
            edges.update(((min(m, k), max(m, k)), (min(n, k), max(n, k))))
        pts = np.vstack([pts, new])
    else:
        raise SystemExit("could not make the outlines conform")

    x, y = pts[t3, 0], pts[t3, 1]
    area = ((x[:, 1] - x[:, 0]) * (y[:, 2] - y[:, 0]) - (x[:, 2] - x[:, 0]) * (y[:, 1] - y[:, 0])) / 2
    t3 = np.where((area < 0)[:, None], t3[:, ::-1], t3)[np.abs(area) > 1e-10]
    return pts, t3


def mesh():
    pts, t3 = triangulate()
    layers = np.array(solid(masks(pts[t3].mean(axis=1))))          # layer x triangle
    n = len(pts)
    vid = lambda k, level: level * n + k
    faces = []
    below = np.zeros(len(t3), bool)
    for level in range(len(LEVELS)):
        above = layers[level] if level < len(layers) else np.zeros(len(t3), bool)
        for a, b, c in t3[below & ~above]:
            faces.append((vid(a, level), vid(b, level), vid(c, level)))        # facing up
        for a, b, c in t3[above & ~below]:
            faces.append((vid(a, level), vid(c, level), vid(b, level)))        # facing down
        below = above
    owner = {}
    for ti, (a, b, c) in enumerate(t3):
        owner[(a, b)], owner[(b, c)], owner[(c, a)] = ti, ti, ti
    for level, here in enumerate(layers):
        for ti in np.nonzero(here)[0]:
            a, b, c = t3[ti]
            for p, q in ((a, b), (b, c), (c, a)):
                other = owner.get((q, p))
                if other is None or not here[other]:
                    p0, q0, q1, p1 = vid(p, level), vid(q, level), vid(q, level + 1), vid(p, level + 1)
                    faces += [(p0, q0, q1), (p0, q1, p1)]
    faces = np.array(faces)
    used, faces = np.unique(faces, return_inverse=True)
    faces = faces.reshape(-1, 3)
    verts = np.column_stack([pts[used % n], np.array(LEVELS)[used // n]])

    # closed and consistently oriented: every edge is used once in each direction
    half = np.vstack([faces[:, [0, 1]], faces[:, [1, 2]], faces[:, [2, 0]]])
    directed = set(map(tuple, half.tolist()))
    if len(directed) != len(half) or any((q, p) not in directed for p, q in directed):
        raise SystemExit("the surface is not closed")
    v0, v1, v2 = verts[faces[:, 0]], verts[faces[:, 1]], verts[faces[:, 2]]
    volume = np.einsum("ij,ij->i", v0, np.cross(v1, v2)).sum() / 6
    return verts, faces, volume


def write_stl(path, verts, faces, revision):
    v0, v1, v2 = verts[faces[:, 0]], verts[faces[:, 1]], verts[faces[:, 2]]
    normal = np.cross(v1 - v0, v2 - v0)
    normal /= np.linalg.norm(normal, axis=1)[:, None]
    with open(path, "wb") as f:
        f.write(("Finertia %s assembly holder, millimetres" % revision).encode("ascii")[:80].ljust(80, b" "))
        f.write(struct.pack("<I", len(faces)))
        rec = np.zeros(len(faces), dtype=[("n", "<f4", 3), ("a", "<f4", 3), ("b", "<f4", 3), ("c", "<f4", 3), ("attr", "<u2")])
        rec["n"], rec["a"], rec["b"], rec["c"] = normal, v0, v1, v2
        f.write(rec.tobytes())


def section(p0, p1, samples=4000):
    """Solid spans of each layer along the line from p0 to p1: a list of (s0, s1, z0, z1)."""
    s = np.linspace(0, 1, samples)
    pts = np.outer(1 - s, p0) + np.outer(s, p1)
    length = math.hypot(p1[0] - p0[0], p1[1] - p0[1])
    spans = []
    for level, here in enumerate(solid(masks(pts))):
        edges = np.flatnonzero(np.diff(np.concatenate([[0], here.astype(int), [0]])))
        spans += [(s[a] * length, s[b - 1] * length, LEVELS[level], LEVELS[level + 1]) for a, b in zip(edges[::2], edges[1::2])]
    return spans, length


def shaded(verts, faces, elev=40.0, azim=-62.0, width=1300):
    """Grey image of the mesh with hidden surfaces removed, in parallel projection from elev above the plate."""
    e, a = math.radians(elev), math.radians(azim)
    toward = np.array([math.cos(e) * math.cos(a), math.cos(e) * math.sin(a), math.sin(e)])      # from the part to the eye
    right = np.array([-math.sin(a), math.cos(a), 0.0])
    up = np.cross(toward, right)
    light = np.array([0.25, -0.50, 0.83])
    tri = verts[faces]
    normal = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0])
    normal /= np.linalg.norm(normal, axis=1)[:, None]
    keep = (normal * toward).sum(axis=1) > 1e-6
    tri, normal = tri[keep], normal[keep]
    u, v, d = ((tri * axis).sum(axis=2) for axis in (right, up, toward))
    scale = 2 * width / (u.max() - u.min() + 4)             # two samples to a pixel, 2 mm margin
    x, y = (u - u.min() + 2) * scale, (v.max() - v + 2) * scale
    w, h = 2 * width, 2 * int(math.ceil((v.max() - v.min() + 4) * scale / 2))
    depth = np.full((h, w), -1e9)
    facing = np.zeros((h, w, 3))
    grey = np.ones((h, w))
    tone = 0.42 + 0.56 * np.clip((normal * light).sum(axis=1) / np.linalg.norm(light), 0, 1)
    for k in range(len(tri)):
        x0, x1 = max(int(x[k].min()), 0), min(int(x[k].max()) + 1, w)
        y0, y1 = max(int(y[k].min()), 0), min(int(y[k].max()) + 1, h)
        (ax, bx, cx), (ay, by, cy) = x[k], y[k]
        den = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
        if abs(den) < 1e-12:
            continue
        gx, gy = np.meshgrid(np.arange(x0, x1) + 0.5, np.arange(y0, y1) + 0.5)
        wa = ((by - cy) * (gx - cx) + (cx - bx) * (gy - cy)) / den
        wb = ((cy - ay) * (gx - cx) + (ax - cx) * (gy - cy)) / den
        wc = 1 - wa - wb
        z = wa * d[k, 0] + wb * d[k, 1] + wc * d[k, 2]
        win = (wa >= -1e-6) & (wb >= -1e-6) & (wc >= -1e-6) & (z > depth[y0:y1, x0:x1])
        depth[y0:y1, x0:x1][win] = z[win]
        grey[y0:y1, x0:x1][win] = tone[k]
        facing[y0:y1, x0:x1][win] = normal[k]
    # a line wherever the surface steps in depth or turns by more than about 30 degrees
    edge = np.zeros((h, w), bool)
    for axis in (0, 1):
        one, other = np.take(facing, range(1, facing.shape[axis]), axis), np.take(facing, range(facing.shape[axis] - 1), axis)
        turn = one.any(axis=2) & other.any(axis=2) & ((one * other).sum(axis=2) < 0.86)
        jump = (np.abs(np.diff(depth, axis=axis)) > 3.0 / scale) | turn
        pad = [(0, 0), (0, 0)]
        for shift in ((0, 1), (1, 0)):
            pad[axis] = shift
            edge |= np.pad(jump, pad)
    grey[edge] = 0.12
    return grey.reshape(h // 2, 2, w // 2, 2).mean(axis=(1, 3))


def drawing(path, verts, faces, volume, revision):
    import matplotlib
    matplotlib.use("pdf")
    import matplotlib.pyplot as plt
    from matplotlib.patches import PathPatch, Polygon, Rectangle
    from matplotlib.path import Path

    sh = shapes()
    page = (297.0, 210.0)                       # A4 landscape, mm
    scale = 1.75                                # paper mm per mm in the plan and the sections
    fig = plt.figure(figsize=(page[0] / 25.4, page[1] / 25.4))
    fig.text(0.04, 0.95, "Finertia %s holder for the LumenPnP" % revision, fontsize=13, weight="bold")
    fig.text(0.04, 0.925, "Dimensions in millimetres; plan and sections at %.2f:1. One board, either face up. Print floor down in "
                          "0.2 mm layers, without supports. Volume %.1f cm³." % (scale, volume / 1000), fontsize=8)

    def view(left, bottom, xlim, ylim):
        ax = fig.add_axes([left / page[0], bottom / page[1], (xlim[1] - xlim[0]) * scale / page[0], (ylim[1] - ylim[0]) * scale / page[1]])
        ax.set_xlim(*xlim); ax.set_ylim(*ylim); ax.axis("off")
        return ax

    half_len = ROW_PITCH + EAR_END
    inner_face = BOARD / 2 + GAP
    ax = view(10, 88, (-half_len - 12, half_len + 16), (-HALF - 16, HALF + 9))
    line = dict(edgecolor="black", linewidth=0.7)
    ax.add_patch(Polygon(sh["base"][0], facecolor="0.90", **line))
    ax.add_patch(Polygon(sh["pocket"][0], facecolor="0.97", edgecolor="none"))
    for p in sh["foot"]:
        ax.add_patch(Polygon(p, facecolor="0.80", edgecolor="black", linewidth=0.4))
    for p in sh["support"]:
        ax.add_patch(Polygon(p, facecolor="0.55", **line))
    outer, inner = sh["block"][0], sh["pocket"][0][::-1]
    ring = Path(np.vstack([outer, outer[:1], inner, inner[:1]]),
                [Path.MOVETO] + [Path.LINETO] * (len(outer) - 1) + [Path.CLOSEPOLY] + [Path.MOVETO] + [Path.LINETO] * (len(inner) - 1) + [Path.CLOSEPOLY])
    ax.add_patch(PathPatch(ring, facecolor="0.72", **line))
    for sx in (1, -1):
        ax.add_patch(Rectangle((sx * inner_face, -NOTCH / 2), sx * WALL, NOTCH, facecolor="0.90", **line))
    ax.add_patch(Polygon(sh["pocket2"][0], facecolor="none", edgecolor="black", linewidth=0.3))
    for p in sh["screw"] + sh["pilot"]:
        ax.add_patch(Polygon(p, facecolor="white", **line))
    for p in sh["arrow"]:
        ax.add_patch(Polygon(p, facecolor="0.75", **line))
    green = dict(facecolor="none", edgecolor="#2f7d4f", linewidth=0.8, linestyle=(0, (4, 2)))
    ax.add_patch(Polygon(rounded_rect(BOARD, BOARD, BOARD_R), **green))
    for sx in (1, -1):
        for sy in (1, -1):
            ax.add_patch(Polygon(circle(sx * HOLE, sy * HOLE, LAND_R), **green))

    def dim(a, b, text, off, rotation=0):
        ax.annotate("", a, b, arrowprops=dict(arrowstyle="<->", linewidth=0.6, shrinkA=0, shrinkB=0))
        ax.text((a[0] + b[0]) / 2 + off[0], (a[1] + b[1]) / 2 + off[1], text, fontsize=7.5, ha="center", va="center", rotation=rotation)

    def witness(x0, y0, x1, y1):
        ax.plot([x0, x1], [y0, y1], color="black", linewidth=0.3)

    def note(text, at, where, **kw):
        ax.annotate(text, at, where, fontsize=7.5, va="center", arrowprops=dict(arrowstyle="-", linewidth=0.4, shrinkA=1, shrinkB=0), **kw)

    for y, x, text in ((-HALF - 3.0, inner_face, "opening %.1f; board %.1f" % (2 * inner_face, BOARD)),
                       (-HALF - 8.0, ROW_PITCH, "%.0f between the plate screws; holes %.1f" % (2 * ROW_PITCH, PLATE_SCREW)),
                       (-HALF - 13.0, half_len, "%.0f" % (2 * half_len))):
        dim((-x, y), (x, y), text, (0, 1.4))
        for sx in (-1, 1):
            witness(sx * x, -PLATE_SCREW / 2 - 0.5 if x == ROW_PITCH else -HALF - 0.4, sx * x, y - 0.8)
    x = -half_len - 7.0
    dim((x, -HALF), (x, HALF), "%.1f" % (2 * HALF), (-1.5, 0), rotation=90)
    for sy in (-1, 1):
        witness(-half_len - 0.4, sy * HALF, x - 0.8, sy * HALF)
    dim((-HOLE, 5.0), (HOLE, 5.0), "%.2f" % (2 * HOLE), (0, 1.3))
    for sx in (-1, 1):
        witness(sx * HOLE, 4.2, sx * HOLE, HOLE - SUPPORT_R - 0.3)
    note("pilot hole %.1f for an M2 screw,\ntwo supports on one diagonal" % PILOT, (HOLE + 0.5, HOLE + 0.3), (20.0, HALF + 5.0))
    note("support under the land, four places;\nfoot from %.1f below the board" % FOOT_BELOW, (-HOLE - 0.9, HOLE + 0.9), (-half_len - 11, HALF + 4.0))
    note("finger notch,\n%.0f wide,\nboth sides" % NOTCH, (inner_face + WALL / 2, -3.5), (half_len + 2.5, -8.0))
    ax.text(sh["arrow"][1][:, 0].mean() - 1.8, -4.0, "arrows point\nto the J2 edge", fontsize=7, ha="center", va="top")
    ax.text(-half_len - 11, HALF + 7.2, "Plan", fontsize=10, weight="bold")
    chain = dict(color="black", linewidth=0.4, linestyle=(0, (8, 2, 1, 2)))
    ax.plot([-half_len - 3, half_len + 3], [0, 0], **chain)
    ax.text(half_len + 3.4, 0.7, "A", fontsize=8); ax.text(-half_len - 4.6, 0.7, "A", fontsize=8)
    d = HALF + 1.2
    ax.plot([-d, d], [-d, d], **chain)
    ax.text(d + 0.3, d + 0.3, "B", fontsize=8); ax.text(-d - 1.7, -d - 1.9, "B", fontsize=8)

    def cut(left, bottom, p0, p1, title, notes):
        spans, length = section(p0, p1)
        axs = view(left, bottom, (-3.5, length + 24), (-3.5, TOP + 5.5))
        axs.add_patch(Rectangle((-3, -3), length + 6, 3, facecolor="0.3", edgecolor="none"))
        axs.text(length / 2, -1.5, "staging plate", color="white", fontsize=7, ha="center", va="center")
        for s0, s1, z0, z1 in spans:
            axs.add_patch(Rectangle((s0, z0), s1 - s0, z1 - z0, facecolor="0.72", edgecolor="none"))
        ux, uy = (p1[0] - p0[0]) / length, (p1[1] - p0[1]) / length
        s = np.linspace(0, length, 4000)
        x, y = p0[0] + s * ux, p0[1] + s * uy
        board = inside([rounded_rect(BOARD, BOARD, BOARD_R)], np.column_stack([x, y])) & (np.hypot(x, y) > 3.2)
        for sx in (1, -1):
            for sy in (1, -1):
                board &= np.hypot(x - sx * HOLE, y - sy * HOLE) > 1.1
        edges = np.flatnonzero(np.diff(np.concatenate([[0], board.astype(int), [0]])))
        for a, b in zip(edges[::2], edges[1::2]):
            axs.add_patch(Rectangle((s[a], UNDERSIDE), s[b - 1] - s[a], BOARD_T, facecolor="#2f7d4f", edgecolor="none", alpha=0.85))
        ytext = TOP + 2.6
        for z, text in sorted(notes, reverse=True):
            ytext = min(z, ytext - 1.9)
            axs.plot([length + 0.5, length + 3.0, length + 5.0], [z, z, ytext], color="black", linewidth=0.3)
            axs.text(length + 5.5, ytext, text, fontsize=7, va="center")
        axs.text(-3, TOP + 3.6, title, fontsize=10, weight="bold")

    d = HALF - 0.3
    cut(10, 49, (-d, -d), (d, d), "Section B–B, through the two supports with a pilot hole",
        [(TOP, "%.1f board top" % TOP), (WALL_TOP, "%.1f wall top" % WALL_TOP), (UNDERSIDE, "%.1f support top" % UNDERSIDE),
         (UNDERSIDE - FOOT_BELOW, "%.1f foot top" % (UNDERSIDE - FOOT_BELOW)), (FLOOR, "%.1f floor" % FLOOR)])
    cut(10, 10, (-half_len, 0), (half_len, 0), "Section A–A",
        [(TOP, "%.1f board top" % TOP), (UNDERSIDE, "%.1f board underside" % UNDERSIDE),
         (UNDERSIDE - NOTCH_BELOW, "%.1f notch floor" % (UNDERSIDE - NOTCH_BELOW)), (EAR, "%.1f ear" % EAR), (FLOOR, "%.1f floor" % FLOOR)])

    axi = fig.add_axes([192 / page[0], 12 / page[1], 98 / page[0], 72 / page[1]])
    axi.imshow(shaded(verts, faces), cmap="gray", vmin=0, vmax=1, interpolation="antialiased")
    axi.axis("off")

    lines = [
        "Fixing. Two screws into holes of the plate grid 60 mm apart in one",
        "row: M4 on the steel plate of v4.2, M3 with a washer and a nut on",
        "an earlier plate. The hole between them lies under the board centre.",
        "",
        "Board. Lower it into the opening with the J2 edge on the side the",
        "arrows point to. It rests on its four lands. Two M2 screws of 6 or",
        "8 mm, through the board into the pilot holes, clamp it. Drive them",
        "until the head touches and no further.",
        "",
        "Before first use, measure the printed part: supports %.1f above its" % UNDERSIDE,
        "underside, opening %.1f across. Fit a bare board and check that its" % (2 * inner_face),
        "top is %.1f above the plate and %.1f above the wall." % (TOP, WALL_BELOW),
        "",
        "Green, dashed: board outline and lands. Green, solid: the board.",
    ]
    fig.text(192 / page[0], 0.875, "\n".join(lines), fontsize=8, va="top", linespacing=1.45)
    fig.savefig(path)


def check(board_path):
    """Compare the holder with the board file; return True when the board fits and the supports clear its parts."""
    import pcbnew

    b = pcbnew.LoadBoard(board_path)
    outline = pcbnew.SHAPE_POLY_SET()
    b.GetBoardPolygonOutlines(outline, True)
    box = outline.BBox()
    cx, cy = box.GetCenter().x / 1e6, box.GetCenter().y / 1e6
    local = lambda p: (p.x / 1e6 - cx, cy - p.y / 1e6)
    ring = outline.Outline(0)
    edge = np.array([local(ring.CPoint(k)) for k in range(ring.PointCount())])
    sh = shapes()
    ok = bool(inside(sh["pocket"], edge).all()) and not inside([rounded_rect(BOARD - 0.02, BOARD - 0.02, BOARD_R)], edge).any()
    print("outline %.2f x %.2f mm; matches the model and lies inside the opening: %s" % (box.GetWidth() / 1e6, box.GetHeight() / 1e6, ok))
    holes = [local(fp.GetPosition()) for fp in b.GetFootprints() if fp.GetReference().startswith("H")]
    off = max(abs(abs(v) - HOLE) for xy in holes for v in xy)
    print("%d mounting holes, each within %.3f mm of the model" % (len(holes), off))
    ok = ok and len(holes) == 4 and off < 0.01

    def rings(poly):
        return [np.array([local(poly.Outline(i).CPoint(k)) for k in range(poly.Outline(i).PointCount())]) for i in range(poly.OutlineCount())]

    def gap(p, q):
        """Smallest distance between two polygon outlines, by dense sampling of both; zero when they overlap."""
        dense = lambda r: np.vstack([np.linspace(a, c, 12, endpoint=False) for a, c in zip(r, np.roll(r, -1, axis=0))])
        dp, dq = dense(p), dense(q)
        if inside([p], dq).any() or inside([q], dp).any():
            return 0.0
        return float(np.sqrt(((dp[:, None, :] - dq[None, :, :]) ** 2).sum(axis=2)).min())

    # The face that is down lies mirrored left to right in the holder. The supports and feet
    # are the same in all four corners, so the board's own coordinates serve for both faces.
    for name, cu, fab in (("shaft", pcbnew.F_Cu, pcbnew.F_Fab), ("motor", pcbnew.B_Cu, pcbnew.B_Fab)):
        best, over = (99.0, ""), set()
        for fp in b.GetFootprints():
            ref = fp.GetReference()
            if ref.startswith("H"):
                continue
            polys = []
            for pad in fp.Pads():
                if pad.IsOnLayer(cu):
                    p = pcbnew.SHAPE_POLY_SET()
                    pad.TransformShapeToPolygon(p, cu, 0, pcbnew.FromMM(0.002), pcbnew.ERROR_INSIDE)
                    polys += rings(p)
            if fp.GetLayer() == cu and not ref.startswith(("FID", "TP")):       # these have no body
                for g in fp.GraphicalItems():
                    if g.GetLayer() == fab and g.Type() == pcbnew.PCB_SHAPE_T:
                        p = pcbnew.SHAPE_POLY_SET()
                        g.TransformShapeToPolygon(p, fab, 0, pcbnew.FromMM(0.002), pcbnew.ERROR_INSIDE)
                        polys += rings(p)
            for q in polys:
                if np.abs(q).max() < HOLE - 4.5:        # nowhere near a corner
                    continue
                for s, f in zip(sh["support"], sh["foot"]):
                    dist = gap(s, q)
                    if dist < best[0]:
                        best = (dist, ref)
                    if gap(f, q) < CLEAR and not ref.startswith(("FID", "TP")):
                        over.add(ref)
        print("%s face down: nearest pad or part body is %.2f mm from a support (%s); at least %.2f wanted" % (name, best[0], best[1], CLEAR))
        print("   over a foot or within %.1f mm of one, so each must be lower than %.1f mm: %s" % (CLEAR, FOOT_BELOW, " ".join(sorted(over)) or "none"))
        ok = ok and best[0] >= CLEAR
    return ok


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("stl")
    ap.add_argument("--drawing", help="also write a dimensioned drawing (PDF)")
    ap.add_argument("--board", help="compare with a KiCad board file (needs KiCad's Python)")
    ap.add_argument("--revision", default="Mk 1.2", help="board revision named in the drawing and the STL header")
    a = ap.parse_args()
    verts, faces, volume = mesh()
    write_stl(a.stl, verts, faces, a.revision)
    size = verts.max(axis=0) - verts.min(axis=0)
    print("%d triangles, closed; %.1f x %.1f x %.1f mm; %.2f cm3" % (len(faces), size[0], size[1], size[2], volume / 1000))
    if a.drawing:
        drawing(a.drawing, verts, faces, volume, a.revision)
    if a.board and not check(a.board):
        raise SystemExit("the holder does not fit this board")


if __name__ == "__main__":
    main()
