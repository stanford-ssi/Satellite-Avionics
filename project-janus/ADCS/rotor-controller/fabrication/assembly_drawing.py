"""Assembly drawing of both faces, with the reference designators the board does not carry.

Run with KiCad's Python (pcbnew and Matplotlib):
    python assembly_drawing.py Rotor.kicad_pcb Finertia-Mk1.2-assembly.pdf

One A4 page per face, each drawn as that face is seen: the board outline, the pads in grey,
the fabrication-layer outline of every footprint and its reference designator. Pad 1 is dark
on every part except two-pad resistors and unpolarised capacitors. A part marked
do-not-populate is crossed out. The back face is mirrored left to right, so the compass
letters on that page have east on the left.

The drawing shows where parts go and which way round. It carries no values; take those from
the bill of materials.
"""
import sys

import matplotlib
matplotlib.use("pdf")
import matplotlib.pyplot as plt
from matplotlib.backends.backend_pdf import PdfPages
from matplotlib.patches import PathPatch
from matplotlib.path import Path
import pcbnew

SCALE = 7.0                     # paper millimetres per board millimetre
PAGE = (210.0, 297.0)           # A4 portrait, mm
ERR = pcbnew.FromMM(0.002)
CAP = 0.72                      # cap height of the default face as a fraction of its size
CHAR = 0.62                     # mean character width as a fraction of its size


def mm(v):
    return v / 1e6


def paths(poly, flip):
    """Matplotlib paths for a KiCad polygon set, holes included."""
    out = []
    for i in range(poly.OutlineCount()):
        verts, codes = [], []
        rings = [poly.Outline(i)] + [poly.Hole(i, h) for h in range(poly.HoleCount(i))]
        for ring in rings:
            n = ring.PointCount()
            if n < 3:
                continue
            pts = [ring.CPoint(k) for k in range(n)]
            verts += [(flip * mm(p.x), mm(p.y)) for p in pts] + [(0.0, 0.0)]
            codes += [Path.MOVETO] + [Path.LINETO] * (n - 1) + [Path.CLOSEPOLY]
        if verts:
            out.append(Path(verts, codes))
    return out


def shape(item, layer):
    p = pcbnew.SHAPE_POLY_SET()
    item.TransformShapeToPolygon(p, layer, 0, ERR, pcbnew.ERROR_INSIDE)
    return p


def polarised(fp):
    ref, name = fp.GetReference(), str(fp.GetFPID().GetLibItemName())
    if ref[:2] in ("TP", "JP") or ref[:3] == "FID" or ref[0] in "HM":
        return False
    if len(list(fp.Pads())) == 2 and (ref[0] == "R" or name.startswith(("C_", "R_")) or "WSL" in name):
        return False
    return True


def face(pdf, board, front):
    cu, fab = (pcbnew.F_Cu, pcbnew.F_Fab) if front else (pcbnew.B_Cu, pcbnew.B_Fab)
    flip = 1.0 if front else -1.0
    outline = pcbnew.SHAPE_POLY_SET()
    board.GetBoardPolygonOutlines(outline, True)
    box = outline.BBox()
    x0, x1 = sorted((flip * mm(box.GetLeft()), flip * mm(box.GetRight())))
    y0, y1 = mm(box.GetTop()), mm(box.GetBottom())
    margin = 1.2
    w, h = (x1 - x0 + 2 * margin) * SCALE, (y1 - y0 + 2 * margin) * SCALE

    fig = plt.figure(figsize=(PAGE[0] / 25.4, PAGE[1] / 25.4))
    left, top = (PAGE[0] - w) / 2, 22.0
    ax = fig.add_axes([left / PAGE[0], 1 - (top + h) / PAGE[1], w / PAGE[0], h / PAGE[1]])
    ax.set_xlim(x0 - margin, x1 + margin)
    ax.set_ylim(y1 + margin, y0 - margin)
    ax.axis("off")

    def points(height_mm):
        return height_mm * SCALE / CAP * 72 / 25.4

    for path in paths(outline, flip):
        ax.add_patch(PathPatch(path, facecolor="none", edgecolor="black", linewidth=0.9))

    fitted, crossed, bare, cathodes, positives = 0, [], [], [], []
    for fp in sorted(board.GetFootprints(), key=lambda f: f.GetReference()):
        if (fp.GetLayer() == pcbnew.F_Cu) != front:
            continue
        ref = fp.GetReference()
        mark = polarised(fp)
        nets = {pad.GetNumber(): pad.GetNetname() for pad in fp.Pads()}
        extent = pcbnew.SHAPE_POLY_SET()
        for pad in fp.Pads():
            if not pad.IsOnLayer(cu):
                continue
            dark = mark and pad.GetNumber() == "1"
            if dark and ref[0] == "D" and pad.GetPinFunction().split("_")[0] == "K":
                cathodes.append(ref)
            if dark and ref[0] == "C" and nets.get("2") == "GND" and nets["1"] != "GND":
                positives.append(ref)
            p = shape(pad, cu)
            extent.Append(p)
            for path in paths(p, flip):
                ax.add_patch(PathPatch(path, facecolor="0.25" if dark else "0.82", edgecolor="none"))
        body = pcbnew.SHAPE_POLY_SET()
        for g in fp.GraphicalItems():
            if g.GetLayer() == fab and g.Type() == pcbnew.PCB_SHAPE_T:
                p = shape(g, fab)
                body.Append(p)
                for path in paths(p, flip):
                    ax.add_patch(PathPatch(path, facecolor="black", edgecolor="none"))
        extent.Append(body)
        if extent.OutlineCount() == 0:  # nothing of this footprint is on the face
            continue
        if body.OutlineCount() == 0:  # no fabrication outline: use the pads
            body = extent
        b = body.BBox()
        cx, cy = flip * mm(b.GetCenter().x), mm(b.GetCenter().y)
        bw, bh = mm(b.GetWidth()), mm(b.GetHeight())
        long_side, short_side = max(bw, bh), min(bw, bh)
        size = max(0.26, min(1.1, 0.60 * short_side, 0.86 * long_side / (CHAR * len(ref)) * CAP))
        ax.text(cx, cy, ref, fontsize=points(size), ha="center", va="center_baseline",
                rotation=90 if bh > 1.25 * bw else 0, color="black", zorder=4,
                bbox=dict(facecolor="white", edgecolor="none", pad=0.25, alpha=0.8))
        if fp.IsDNP():
            crossed.append(ref)
            e = extent.BBox()
            ex, ey = flip * mm(e.GetCenter().x), mm(e.GetCenter().y)
            ew, eh = mm(e.GetWidth()) / 2 + 0.12, mm(e.GetHeight()) / 2 + 0.12
            for k in (-1, 1):
                ax.plot([ex - ew, ex + ew], [ey - k * eh, ey + k * eh], color="black", linewidth=1.0, zorder=5)
        elif fp.IsExcludedFromBOM():
            bare.append(ref)
        else:
            fitted += 1

    letters = (("N", (x0 + x1) / 2, y0 - 0.55), ("S", (x0 + x1) / 2, y1 + 0.55),
               ("W" if front else "E", x0 - 0.55, (y0 + y1) / 2), ("E" if front else "W", x1 + 0.55, (y0 + y1) / 2))
    for text, x, y in letters:
        ax.text(x, y, text, fontsize=points(0.55), ha="center", va="center", color="0.45")

    tb = board.GetTitleBlock()
    name = tb.GetTitle().split("|")[0].strip()
    which = ("shaft face (KiCad front layer), seen from the shaft tip" if front
             else "motor face (KiCad back layer), seen from the motor; mirrored left to right relative to the shaft face")
    fig.text(left / PAGE[0], 1 - 12.0 / PAGE[1], "%s %s assembly drawing" % (name, tb.GetRevision()), fontsize=13, weight="bold")
    fig.text(left / PAGE[0], 1 - 18.0 / PAGE[1], which, fontsize=9)
    lines = [
        "Scale %g:1. Board file dated %s. %d parts to fit on this face." % (SCALE, tb.GetDate(), fitted),
        "Dark pad: pad 1%s%s." % ((". It is the cathode on " + ", ".join(cathodes)) if cathodes else "",
                                   ((" and" if cathodes else ". It is") + " the positive terminal on " + ", ".join(positives)) if positives else ""),
        "Crossed out, not fitted: %s." % (", ".join(crossed) or "none"),
        "Footprints without a part: %s." % (", ".join(bare) or "none"),
        "N is the edge with J2, S the edge the motor ribbon comes round. Values and part numbers are in the bill of materials.",
    ]
    y = 1 - (top + h + 8.0) / PAGE[1]
    for line in lines:
        fig.text(left / PAGE[0], y, line, fontsize=8, wrap=True)
        y -= 5.0 / PAGE[1]
    pdf.savefig(fig)
    plt.close(fig)
    return fitted, crossed


def main(source, target):
    board = pcbnew.LoadBoard(source)
    with PdfPages(target) as pdf:
        for front in (True, False):
            fitted, crossed = face(pdf, board, front)
            print("%s: %d parts to fit, %d crossed out" % ("front" if front else "back", fitted, len(crossed)))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
