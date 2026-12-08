"""Capacitance between two parallel outer-layer tracks, and the charge a logic edge couples across.

Run with Python 3, NumPy and SciPy. Example, U8's output beside the MRAM chip select on Mk 1.2:
    python track_coupling.py --width 130 --gap 132 --length 5.26 --swing 3.3 --load 22 --gain 5

Cross-section dimensions are micrometres. The two tracks lie on an outer layer over a ground
plane. The laminate and solder-mask values are those of can_impedance.py. Two cases are solved:
no solder mask, and mask as a slab that covers the tracks and fills the space between them,
which overstates the coupling. The real mask profile lies between the two.

The charge bound assumes that all of C * dV arrives on the load capacitor and that the driver
of the victim track removes none of it. It is an upper bound on one sample and not an average:
opposite edges carry opposite charge. Outside the model: the rest of each track, vias, pads and
component bodies. Check it on the board by comparing readings with the aggressor idle and busy.
"""
import argparse

import numpy as np
from scipy.constants import epsilon_0
from scipy.sparse import coo_matrix
from scipy.sparse.linalg import spsolve


def mutual(width, gap, height, copper, er_laminate, er_mask, mask, step):
    """Mutual and total capacitance per metre (F/m) of the victim track; lengths in micrometres."""
    half, top = 1200.0, 900.0  # grounded box: half-width and height
    xs, ys = np.arange(-half, half + step / 2, step), np.arange(0.0, top + step / 2, step)
    gx, gy = np.meshgrid(xs, ys)
    eps = np.ones_like(gx)
    eps[gy <= height] = er_laminate
    if mask > 0:
        eps[(gy > height) & (gy <= height + copper + mask)] = er_mask

    def track(x0):
        return (gx >= x0) & (gx <= x0 + width) & (gy >= height) & (gy <= height + copper)

    aggressor, victim = track(-gap / 2 - width), track(gap / 2)
    fixed = aggressor | victim | (gy == 0) | (gy == ys[-1]) | (gx == xs[0]) | (gx == xs[-1])
    idx = np.arange(gx.size).reshape(gx.shape)
    a, b, g = [], [], []
    for p, q, ep, eq in ((idx[:, :-1], idx[:, 1:], eps[:, :-1], eps[:, 1:]),
                         (idx[:-1, :], idx[1:, :], eps[:-1, :], eps[1:, :])):
        a.append(p.ravel()), b.append(q.ravel()), g.append(((ep + eq) / 2).ravel())
    a, b, g = (np.concatenate(v) for v in (a, b, g))
    n = gx.size
    lap = coo_matrix((np.concatenate([g, g, -g, -g]), (np.concatenate([a, b, a, b]), np.concatenate([a, b, b, a]))),
                     shape=(n, n)).tocsr()

    def charges(driven):
        v = np.where(driven, 1.0, 0.0).ravel()
        free = ~fixed.ravel()
        v[free] = spsolve(lap[free][:, free].tocsc(), -(lap[free][:, ~free] @ v[~free]))
        return epsilon_0 * (lap @ v)  # charge per metre at each node, for 1 V on the driven track

    q = charges(aggressor)
    return -q[victim.ravel()].sum(), charges(victim)[victim.ravel()].sum()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--width", type=float, default=130.0, help="track width, um")
    ap.add_argument("--gap", type=float, default=132.0, help="edge-to-edge gap, um")
    ap.add_argument("--height", type=float, default=116.4, help="laminate between the tracks and the plane, um")
    ap.add_argument("--copper", type=float, default=40.64, help="finished outer copper, um")
    ap.add_argument("--er", type=float, default=4.16, help="laminate relative permittivity")
    ap.add_argument("--mask-er", type=float, default=3.8, help="solder-mask relative permittivity")
    ap.add_argument("--mask", type=float, default=15.24, help="solder mask over the copper, um")
    ap.add_argument("--step", type=float, default=2.5, help="grid step, um")
    ap.add_argument("--length", type=float, default=5.26, help="length run side by side, mm")
    ap.add_argument("--swing", type=float, default=3.3, help="aggressor edge, V")
    ap.add_argument("--load", type=float, default=22.0, help="capacitor that takes the charge, pF")
    ap.add_argument("--gain", type=float, default=5.0, help="reading per ampere, V/A")
    a = ap.parse_args()

    print("Two %.0f um tracks, %.0f um apart, %.1f um above the plane, %.2f um copper" % (a.width, a.gap, a.height, a.copper))
    for name, mask in (("no solder mask", 0.0), ("mask as a slab", a.mask)):
        cm, ct = mutual(a.width, a.gap, a.height, a.copper, a.er, a.mask_er, mask, a.step)
        coarse, _ = mutual(a.width, a.gap, a.height, a.copper, a.er, a.mask_er, mask, 2 * a.step)
        c = cm * a.length * 1e-3
        q = c * a.swing
        dv = q / (a.load * 1e-12)
        print("  %-15s mutual %.1f pF/m (%.1f at twice the step), victim total %.0f pF/m"
              % (name + ":", cm * 1e12, coarse * 1e12, ct * 1e12))
        print("  %-15s over %.2f mm: %.3f pF; a %.1f V edge moves %.2f pC; on %.0f pF that is %.1f mV, %.1f mA at %.1f V/A"
              % ("", a.length, c * 1e12, a.swing, q * 1e12, a.load, dv * 1e3, dv / a.gain * 1e3, a.gain))


if __name__ == "__main__":
    main()
