"""Prove that each check fires: seed one defect per check into a temporary copy.

A check that never reports anything is indistinguishable from one that does not
work, so run this after changing the checks. Run with checks/selftest.sh.
"""
import argparse
import copy
import json
import math
import shutil
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import pcbnew  # noqa: E402
import kboard  # noqa: E402
import rules  # noqa: E402
from run import copy_project  # noqa: E402


def errors(findings):
    return [t for level, t in findings if level == "error"]


def new_via(b, net, x_mm, y_mm):
    v = pcbnew.PCB_VIA(b.b)
    v.SetViaType(b.vias[0].GetViaType())  # the board's vias are all through vias
    v.SetLayerPair(b.id["F.Cu"], b.id["B.Cu"])
    v.SetWidth(b.id["F.Cu"], pcbnew.FromMM(0.5))
    v.SetDrill(pcbnew.FromMM(0.3))
    v.SetPosition(pcbnew.VECTOR2I(pcbnew.FromMM(x_mm), pcbnew.FromMM(y_mm)))
    v.SetNet(b.b.FindNet(net))
    b.b.Add(v)
    return v


def new_track(b, net, x1, y1, x2, y2, width_mm):
    t = pcbnew.PCB_TRACK(b.b)
    t.SetStart(pcbnew.VECTOR2I(pcbnew.FromMM(x1), pcbnew.FromMM(y1)))
    t.SetEnd(pcbnew.VECTOR2I(pcbnew.FromMM(x2), pcbnew.FromMM(y2)))
    t.SetWidth(pcbnew.FromMM(width_mm))
    t.SetLayer(b.id["F.Cu"])
    t.SetNet(b.b.FindNet(net))
    b.b.Add(t)
    return t


def reload(b, path):
    pcbnew.SaveBoard(str(path), b.b)
    return kboard.Board(path)


def seed_weak_join(b, cfg, path):
    """Add a track stub whose rounded end clips a signal pad by 4 um and touches no other copper.

    The Mk 1.0 defect was a via touching a pad this way. A stub on the front layer is
    used here because KiCad gives a new via the net of whatever plane it passes through
    when the board is saved or loaded, so a seeded via does not keep the pad's net.
    """
    front, width, length, bite = b.id["F.Cu"], 0.15, 0.05, 0.004
    fills = {str(z.GetNetname()) for z in b.b.Zones() if not z.GetIsRuleArea()}
    on_front = [it for it in b.items() if front in it.layers]
    for p in b.pads:
        net = str(p.GetNetname())
        if not net or net in fills or net.startswith("unconnected") or not p.IsOnLayer(front):
            continue
        box = p.GetBoundingBox()
        cx, cy = kboard.mm(box.GetCenter().x), kboard.mm(box.GetCenter().y)
        half = kboard.mm(box.GetWidth()) / 2
        pad_poly = pcbnew.SHAPE_POLY_SET()
        p.TransformShapeToPolygon(pad_poly, front, 0, kboard.ARC_ERROR, pcbnew.ERROR_INSIDE)
        for sign in (1, -1):
            x = cx + sign * (half + width / 2 - bite)
            stub = new_track(b, net, x, cy, x + sign * length, cy, width)
            probe = pcbnew.SHAPE_POLY_SET()
            stub.TransformShapeToPolygon(probe, front, 0, kboard.ARC_ERROR, pcbnew.ERROR_INSIDE)
            touch = kboard.overlap_area(probe, pad_poly)
            alone = not any(it.obj is not p and kboard.overlap_area(probe, it.poly(front)) > 0 for it in on_front)
            if alone and 0 < touch < cfg["weak_joins"]["min_overlap_mm2"]:
                nb = reload(b, path)
                kept = [t for t in nb.tracks if str(t.GetNetname()) == net
                        and abs(kboard.mm(t.GetStart().x) - x) < 1e-3 and abs(kboard.mm(t.GetStart().y) - cy) < 1e-3]
                if len(kept) != 1:
                    raise RuntimeError("the seeded stub did not keep net %s through save and load" % net)
                return nb, "track stub clipping %s by %.5f mm^2" % (b.pad_label(p), touch)
            b.b.Remove(stub)
    raise RuntimeError("no pad found for the weak-join seed")


def seed_keepout(b, cfg, path):
    area = next(a for a in b.rule_areas() if a["no_via"])
    c = area["outline"].BBox().GetCenter()
    new_via(b, cfg["return_vias"]["ground_nets"][0], kboard.mm(c.x), kboard.mm(c.y))
    return reload(b, path), "ground via in the middle of rule area '%s'" % area["name"]


def seed_return_via(b, cfg, path):
    """Remove the ground vias near one fast-net via that currently passes."""
    rv = cfg["return_vias"]
    ref = {b.id[k]: v for k, v in rv["layer_reference"].items()}
    gnd = [v for v in b.vias if v.GetNetname() in rv["ground_nets"]]
    for v in b.vias:
        net = v.GetNetname()
        if not rules._match(rv["fast_nets"], net) or len({ref[l] for l in b.via_layers(v) if l in ref}) < 2:
            continue
        p = v.GetPosition()
        near = [g for g in gnd if math.hypot(p.x - g.GetPosition().x, p.y - g.GetPosition().y) <= pcbnew.FromMM(rv["max_distance_mm"])]
        if near:
            for g in near:
                b.b.Remove(g)
            return reload(b, path), "%d ground vias removed beside the %s via" % (len(near), net)
    raise RuntimeError("no passing fast-net via found for the return-via seed")


def seed_track_loop(b, cfg, path):
    """Three tracks of one net closing a triangle, clear of the board."""
    net = cfg["return_vias"]["ground_nets"][0]
    new_track(b, net, 120.0, 90.0, 121.0, 90.0, 0.15)
    new_track(b, net, 121.0, 90.0, 120.5, 91.0, 0.15)
    new_track(b, net, 120.5, 91.0, 120.0, 90.0, 0.15)
    return reload(b, path), "three %s tracks closed into a triangle" % net


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--project", type=Path, default=HERE.parent)
    ap.add_argument("--config", type=Path, default=HERE / "config.json")
    ap.add_argument("--kicad-cli")
    args = ap.parse_args()
    cfg = json.loads(args.config.read_text(encoding="utf-8"))
    project = args.project.resolve()
    results = []

    def record(name, what, fired):
        results.append(fired)
        print("%-12s %-4s %s" % (name, "ok" if fired else "MISS", what))

    with tempfile.TemporaryDirectory(prefix="finertia-selftest-") as tmp:
        work = Path(tmp)
        copy_project(project, work)
        src = work / cfg["board"]

        clean = kboard.Board(src)
        items, parts = clean.items(), clean.parts()
        base = {
            "weak_joins": len(errors(rules.weak_joins(clean, items, cfg["weak_joins"]))),
            "keepouts": len(errors(rules.keepouts(clean, items, cfg["keepouts"]))),
            "return_vias": len(errors(rules.return_vias(clean, items, cfg["return_vias"]))),
            "track_loops": len(errors(rules.track_loops(clean, items, cfg["track_loops"]))),
        }
        print("clean board: %s" % ", ".join("%s %d errors" % kv for kv in base.items()))

        for name, seed, check, key in (
            ("weak_joins", seed_weak_join, rules.weak_joins, "weak_joins"),
            ("keepouts", seed_keepout, rules.keepouts, "keepouts"),
            ("return_vias", seed_return_via, rules.return_vias, "return_vias"),
            ("track_loops", seed_track_loop, rules.track_loops, "track_loops"),
        ):
            trial = work / ("seed-" + name + ".kicad_pcb")
            shutil.copy2(src, trial)
            b, what = seed(kboard.Board(trial), cfg, trial)
            found = errors(check(b, b.items(), cfg[key]))
            record(name, what + " -> %d errors" % len(found), len(found) > base[name])

        c = copy.deepcopy(cfg["path_width"])
        c["paths"][0]["min_width_mm"] = 3.9
        record("path_width", "limit raised to 3.9 mm", bool(errors(rules.path_width(clean, items, c))))

        p2 = copy.deepcopy(parts)
        cap = next(p for p in p2 if "VBATT" in p["nets"].values() and p["ref"].startswith("C"))
        cap["fields"]["Voltage"] = "16 V"
        record("cap_voltage", "%s on VBATT relabelled 16 V" % cap["ref"],
               any(cap["ref"] + " " in e for e in errors(rules.cap_voltage(clean, p2, cfg["cap_voltage"]))))

        c = copy.deepcopy(cfg["heights"])
        c["motor_face_layer"] = "F.Cu"
        record("heights", "shaft face treated as the motor face", bool(errors(rules.heights(clean, parts, c))))

        before = len(errors(rules.team_parts(clean, parts, cfg["team_parts"], project)))
        p2 = copy.deepcopy(parts)
        good = next(p for p in p2 if p["fields"].get("MPN") in cfg["team_parts"].get("standard_mpns", []))
        for p in p2:
            if p["ref"] == good["ref"]:
                p["fields"]["MPN"] = "NOT-A-TEAM-PART"
        record("team_parts", "%s given an unlisted part number" % good["ref"],
               len(errors(rules.team_parts(clean, p2, cfg["team_parts"], project))) == before + 1)

        c = copy.deepcopy(cfg["doc_numbers"])
        c["constants"]["rotor_inertia_kgm2"] *= 2
        record("doc_numbers", "rotor inertia doubled", bool(errors(rules.doc_numbers(c, project))))

    print("\n%s" % ("Every check fired on its seeded defect." if all(results) else "At least one check missed its defect."))
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
