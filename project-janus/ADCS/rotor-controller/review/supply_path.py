"""DC resistance of a supply path on the routed board.

Run with KiCad's Python, which carries pcbnew, NumPy, SciPy and Matplotlib:
    $KPY review/supply_path.py Rotor.kicad_pcb
    $KPY review/supply_path.py Rotor.kicad_pcb --probe In3.Cu 106.24 109.08 \
        --plot In3.Cu review/Finertia-Mk1.2-vbatt-path.png

The net's copper on each layer is taken from KiCad as plotted (pads, tracks,
via lands and the stored zone fills, with the clearance holes that other nets
cut in a pour) and divided into square cells. Each layer is a resistive sheet
of uniform thickness. A via is a plated barrel joining the layers it passes,
attached to each layer over the area of its drill. The pad named by --from is
held at one potential and the pads named by --to at another; the current that
flows gives the resistance. The resistance is also divided among the layers and
the vias by the power each dissipates, which is exact for a resistive network:
R = sum(P_k) / I^2.

Outside the model: copper thickness tolerance and etch profile, outer-layer
plating beyond the nominal thickness, solder and component leads (a terminal
pad is an equipotential), connector contact resistance and self-heating. The
barrel plating thickness is an assumption, so read the via share with that in
mind. The result is a prediction. Check it on the board with a four-wire
measurement from the J2 contact to the bridge supply pins, or with the voltage
between TP1 and C26 at a known current.
"""
import argparse
import math
import sys
from pathlib import Path as FsPath

import numpy as np
from matplotlib.path import Path
from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import connected_components
from scipy.sparse.linalg import spsolve

sys.path.insert(0, str(FsPath(__file__).resolve().parent.parent / "checks"))
import kboard  # noqa: E402

RHO_20 = 1.724e-8  # ohm metre: annealed copper at 20 C, 100 % IACS
ALPHA_20 = 0.00393  # per kelvin, referred to 20 C
K_COPPER = 390.0  # W/(m K), assumed for the conduction estimate


def chain(c):
    return np.array([(kboard.mm(c.CPoint(i).x), kboard.mm(c.CPoint(i).y)) for i in range(c.PointCount())])


def raster(poly, xs, ys, holes=True):
    """Cells whose centres lie inside a polygon set."""
    grid = np.zeros((len(ys), len(xs)), bool)
    for i in range(poly.OutlineCount()):
        pts = chain(poly.Outline(i))
        j0, j1 = np.searchsorted(xs, [pts[:, 0].min(), pts[:, 0].max()])
        i0, i1 = np.searchsorted(ys, [pts[:, 1].min(), pts[:, 1].max()])
        if j1 <= j0 or i1 <= i0:
            continue
        gx, gy = np.meshgrid(xs[j0:j1], ys[i0:i1])
        q = np.column_stack([gx.ravel(), gy.ravel()])
        inside = Path(pts).contains_points(q)
        if holes:
            for k in range(poly.HoleCount(i)):
                inside &= ~Path(chain(poly.Hole(i, k))).contains_points(q)
        grid[i0:i1, j0:j1] |= inside.reshape(gx.shape)
    return grid


def solve(board, items, a, holes=True):
    h = a.grid
    union = board.net_union(items, a.net)
    layers = [l for l in board.cu if l in union]
    order = {l: board.cu.index(l) for l in layers}
    if len(a.copper) != len(board.cu) or len(a.dielectric) != len(board.cu) - 1:
        sys.exit("give one copper thickness per layer and one dielectric thickness per gap")
    top, z = 0.0, []
    for k, t in enumerate(a.copper):  # mid-plane of each copper layer, micrometres from the top face
        z.append(top + t / 2.0)
        top += t + (a.dielectric[k] if k < len(a.dielectric) else 0.0)

    boxes = [kboard.bbox(union[l]) for l in layers]
    x0, y0 = kboard.mm(min(b[0] for b in boxes)) - h, kboard.mm(min(b[1] for b in boxes)) - h
    x1, y1 = kboard.mm(max(b[2] for b in boxes)) + h, kboard.mm(max(b[3] for b in boxes)) + h
    xs, ys = np.arange(x0 + h / 2, x1, h), np.arange(y0 + h / 2, y1, h)

    ident, n = {}, 0
    for l in layers:
        g = raster(union[l], xs, ys, holes)
        idx = np.full(g.shape, -1, np.int64)
        idx[g] = n + np.arange(int(g.sum()))
        n += int(g.sum())
        ident[l] = idx

    def in_poly(l, poly):
        return ident[l][raster(poly, xs, ys) & (ident[l] >= 0)]

    def in_disc(l, c, r):
        j0, j1 = np.searchsorted(xs, [c[0] - r, c[0] + r])
        i0, i1 = np.searchsorted(ys, [c[1] - r, c[1] + r])
        gx, gy = np.meshgrid(xs[j0:j1], ys[i0:i1])
        sub = ident[l][i0:i1, j0:j1]
        return sub[((gx - c[0]) ** 2 + (gy - c[1]) ** 2 <= r * r) & (sub >= 0)]

    pads = {it.label[4:]: it for it in items if it.kind == "pad" and it.net == a.net}
    missing = [p for p in [a.source] + a.to if p not in pads]
    if missing:
        sys.exit("%s: pads %s are not on this net" % (a.net, ", ".join(missing)))

    def pad_cells(names):
        return np.concatenate([in_poly(l, pads[p].poly(l)) for p in names for l in pads[p].layers if l in ident])

    src, snk = pad_cells([a.source]), pad_cells(a.to)
    groups = [src, snk]  # cells held at one potential

    ea, eb, eg, tag, ex, ey = [], [], [], [], [], []
    rho = RHO_20
    plating = a.plating * 1e-6
    nvias = 0
    for it in items:
        if it.kind != "via" or it.net != a.net:
            continue
        drill = kboard.mm(it.obj.GetDrillValue())
        barrel = math.pi * (drill * 1e-3 - plating) * plating  # m^2, annulus inside the drilled hole
        rings = [(l, in_disc(l, it.pos, drill / 2.0)) for l in layers if l in it.layers]
        rings = [(l, c) for l, c in rings if len(c)]
        groups += [c for l, c in rings]
        for (la, ca), (lb, cb) in zip(rings, rings[1:]):
            dz = abs(z[order[lb]] - z[order[la]]) * 1e-6
            ea.append([ca[0]]), eb.append([cb[0]]), eg.append([barrel / (rho * dz)]), tag.append([-1])
            ex.append([it.pos[0]]), ey.append([it.pos[1]])
        nvias += 1
    gx, gy = np.meshgrid(xs, ys)
    for l in layers:
        idx, g = ident[l], a.copper[order[l]] * 1e-6 / rho  # a square cell of a sheet: thickness / resistivity
        for p, q, mx, my in ((idx[:, :-1], idx[:, 1:], gx[:, :-1] + h / 2, gy[:, :-1]),
                             (idx[:-1, :], idx[1:, :], gx[:-1, :], gy[:-1, :] + h / 2)):
            m = (p >= 0) & (q >= 0)
            ea.append(p[m]), eb.append(q[m]), eg.append(np.full(int(m.sum()), g))
            tag.append(np.full(int(m.sum()), order[l])), ex.append(mx[m]), ey.append(my[m])
    ea, eb, eg, tag, ex, ey = (np.concatenate(v) for v in (ea, eb, eg, tag, ex, ey))

    # Merge every equipotential group into one node.
    ma = np.concatenate([np.full(len(c) - 1, c[0]) for c in groups if len(c) > 1])
    mb = np.concatenate([c[1:] for c in groups if len(c) > 1])
    nn, lab = connected_components(coo_matrix((np.ones(len(ma)), (ma, mb)), shape=(n, n)), directed=False)
    s, t = lab[src[0]], lab[snk[0]]
    if s == t:
        sys.exit("the source and sink pads overlap")
    na, nb = lab[ea], lab[eb]
    live = na != nb
    na, nb, eg, tag, ex, ey = na[live], nb[live], eg[live], tag[live], ex[live], ey[live]

    # Keep the copper that is actually joined to the source.
    _, comp = connected_components(coo_matrix((eg, (na, nb)), shape=(nn, nn)), directed=False)
    if comp[s] != comp[t]:
        sys.exit("%s: no copper joins %s to %s at this grid" % (a.net, a.source, ", ".join(a.to)))
    keep = (comp[na] == comp[s])
    na, nb, eg, tag, ex, ey = na[keep], nb[keep], eg[keep], tag[keep], ex[keep], ey[keep]
    free = np.flatnonzero((comp == comp[s]) & (np.arange(nn) != s) & (np.arange(nn) != t))
    pos = np.full(nn, -1, np.int64)
    pos[free] = np.arange(len(free))

    rows = np.concatenate([na, nb, na, nb])
    cols = np.concatenate([na, nb, nb, na])
    vals = np.concatenate([eg, eg, -eg, -eg])
    f = (pos[rows] >= 0)
    rhs = np.zeros(len(free))
    hit = f & (cols == s)  # the source is at 1 V, the sink at 0 V
    np.add.at(rhs, pos[rows[hit]], -vals[hit])
    f &= pos[cols] >= 0
    lap = coo_matrix((vals[f], (pos[rows[f]], pos[cols[f]])), shape=(len(free), len(free))).tocsc()
    v = np.full(nn, np.nan)
    v[s], v[t] = 1.0, 0.0
    v[free] = spsolve(lap, rhs)

    dv = v[na] - v[nb]
    power = eg * dv * dv  # watts with 1 V across the path
    total = power.sum()  # equals the current in amperes at 1 V
    cells = {l: int(((ident[l] >= 0) & (comp[lab[np.maximum(ident[l], 0)]] == comp[s])).sum()) for l in layers}
    return {
        "R": 1.0 / total, "I": total, "power": power, "tag": tag, "ex": ex, "ey": ey, "g": eg, "dv": dv,
        "layers": layers, "order": order, "cells": cells, "vias": nvias, "xs": xs, "ys": ys,
        "v": {l: np.where(ident[l] >= 0, v[lab[np.maximum(ident[l], 0)]], np.nan) for l in layers},
        "nodes": len(free),
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("board")
    ap.add_argument("--net", default="VBATT")
    ap.add_argument("--from", dest="source", default="J2.3")
    ap.add_argument("--to", nargs="+", default=["U7.7", "U7.8"])
    ap.add_argument("--grid", type=float, default=0.025, help="cell size, mm")
    ap.add_argument("--copper", type=float, nargs="+", default=[35, 15.2, 15.2, 15.2, 15.2, 35],
                    help="copper thickness per layer from the top, micrometres (JLC06161H-2116A nominal)")
    ap.add_argument("--dielectric", type=float, nargs="+", default=[116.4, 130.0, 932.8, 130.0, 116.4],
                    help="dielectric thickness per gap from the top, micrometres")
    ap.add_argument("--plating", type=float, default=18.0, help="via barrel plating, micrometres (assumed)")
    ap.add_argument("--current", type=float, nargs="+", default=[0.383, 1.21],
                    help="bus currents to report, A (load_switch_budget.py: 0.29 A phase bound; stall)")
    ap.add_argument("--hot", type=float, default=85.0, help="a second copper temperature to report, C")
    ap.add_argument("--probe", nargs=3, action="append", default=[], metavar=("LAYER", "X", "Y"),
                    help="report the dissipation and current density within --radius of a point")
    ap.add_argument("--radius", type=float, default=0.5, help="probe radius, mm")
    ap.add_argument("--plot", nargs=2, metavar=("LAYER", "PNG"))
    a = ap.parse_args()

    board = kboard.Board(a.board)
    items = board.items()
    r = solve(board, items, a)
    name = board.name
    hot = 1.0 + ALPHA_20 * (a.hot - 20.0)
    imax = max(a.current)
    print("%s from %s to %s on %s" % (a.net, a.source, ", ".join(a.to), FsPath(a.board).name))
    print("  grid %.3f mm, %d unknowns, %d vias on the net, barrel plating %.0f um (assumed)"
          % (a.grid, r["nodes"], r["vias"], a.plating))
    print("  resistance %.2f mohm at 20 C, %.2f mohm at %.0f C" % (r["R"] * 1e3, r["R"] * hot * 1e3, a.hot))
    for i in a.current:
        print("  at %.3f A: drop %.1f mV, dissipation %.2f mW (20 C); %.1f mV, %.2f mW (%.0f C)"
              % (i, i * r["R"] * 1e3, i * i * r["R"] * 1e3, i * r["R"] * hot * 1e3, i * i * r["R"] * hot * 1e3, a.hot))
    print("  share of the resistance, by where the power is dissipated")
    for l in r["layers"]:
        p = r["power"][r["tag"] == r["order"][l]].sum()
        if p > 1e-6 * r["I"]:
            print("    %-7s %6.2f mohm  (%.1f um copper, %.1f mm^2 on the path)"
                  % (name[l], p / r["I"] ** 2 * 1e3, a.copper[r["order"][l]], r["cells"][l] * a.grid ** 2))
    print("    %-7s %6.2f mohm" % ("vias", r["power"][r["tag"] == -1].sum() / r["I"] ** 2 * 1e3))

    for lname, x, y in a.probe:
        x, y, k = float(x), float(y), r["order"][board.id[lname]]
        m = (r["tag"] == k) & ((r["ex"] - x) ** 2 + (r["ey"] - y) ** 2 <= a.radius ** 2)
        if not m.any():
            print("  probe %s (%.2f, %.2f): no copper of this net" % (lname, x, y))
            continue
        share = r["power"][m].sum() / r["I"] ** 2
        t = a.copper[k] * 1e-6
        # Current in one cell link, per ampere through the path, over the link's cross-section.
        j = (r["g"][m] * np.abs(r["dv"][m])).max() / r["I"] / (a.grid * 1e-3 * t) * 1e-6  # A/mm^2 per A
        p = imax * imax * share * hot
        dt = p * math.log(2.0 / a.radius) / (2 * math.pi * K_COPPER * t) if a.radius < 2.0 else float("nan")
        print("  within %.2f mm of (%.2f, %.2f) on %s: %.2f mohm; at %.2f A and %.0f C %.2f mW, "
              "largest cell current density %.0f A/mm^2" % (a.radius, x, y, lname, share * 1e3, imax, a.hot, p * 1e3, j * imax))
        print("    conducted through this layer's copper alone out to 2 mm, that is a rise of about %.2f K" % dt)

    filled = solve(board, items, a, holes=False)
    print("  with every clearance hole in the net's copper filled: %.2f mohm at 20 C (%.2f mohm less)"
          % (filled["R"] * 1e3, (r["R"] - filled["R"]) * 1e3))

    if a.plot:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
        l = board.id[a.plot[0]]
        k, xs, ys, h = r["order"][l], r["xs"], r["ys"], a.grid
        v = r["v"][l]
        cu = ~np.isnan(v)
        gyv, gxv = np.gradient(np.where(cu, v, 0.0), h * 1e-3)
        # Sheet current per metre is the gradient over the sheet resistance; divide by thickness for A/m^2.
        jmag = np.hypot(gxv, gyv) / RHO_20 / r["I"] * imax * 1e-6
        edge = ~(cu & np.roll(cu, 1, 0) & np.roll(cu, -1, 0) & np.roll(cu, 1, 1) & np.roll(cu, -1, 1))
        jmag[~cu | edge] = np.nan  # the difference is not a gradient across a copper edge
        rows, cols = np.flatnonzero(cu.any(1)), np.flatnonzero(cu.any(0))
        ext = [xs[cols[0]] - h / 2, xs[cols[-1]] + h / 2, ys[rows[-1]] + h / 2, ys[rows[0]] - h / 2]
        sl = (slice(rows[0], rows[-1] + 1), slice(cols[0], cols[-1] + 1))
        fig, ax = plt.subplots(figsize=(6.4, 7.6), dpi=200)
        im = ax.imshow(jmag[sl], extent=ext, cmap="viridis", vmin=0, vmax=np.nanpercentile(jmag, 99.5),
                       interpolation="nearest")
        drop = (1.0 - v) * imax * r["R"] * 1e3  # mV below the source pad at the largest current
        cs = ax.contour(xs[sl[1]], ys[sl[0]], drop[sl], levels=12, colors="white", linewidths=0.5)
        ax.clabel(cs, fmt="%.1f", fontsize=5)
        for lname, x, y in a.probe:
            if lname == a.plot[0]:
                ax.plot(float(x), float(y), "+", color="red", markersize=9, markeredgewidth=1.0)
        ax.set_aspect("equal")
        ax.set_xlabel("x, mm (board coordinates)")
        ax.set_ylabel("y, mm (board coordinates, increasing down the page as in KiCad)")
        ax.set_title("%s on %s: current density at %.2f A through %s to %s\n"
                     "%.1f um copper at 20 C, %.3f mm cells; contours: drop below %s, mV; + probes"
                     % (a.net, a.plot[0], imax, a.source, ", ".join(a.to), a.copper[k], h, a.source), fontsize=7)
        fig.colorbar(im, ax=ax, shrink=0.8, label="current density, A/mm$^2$ (colour scale ends at the 99.5th percentile)")
        fig.savefig(a.plot[1], bbox_inches="tight")
        print("  wrote %s" % a.plot[1])


if __name__ == "__main__":
    main()
