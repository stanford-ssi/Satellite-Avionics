"""The checks. Each returns a list of findings: (level, text), level 'error' or 'note'.

Geometry comes from kboard.Board. Nothing here imports KiCad directly.
"""
import csv
import math
import re
from pathlib import Path

import kboard


def _match(patterns, name):
    return any(re.fullmatch(p, name) for p in patterns)


class _Sets:
    """Union-find over item indices."""

    def __init__(self, n):
        self.p = list(range(n))

    def find(self, a):
        while self.p[a] != a:
            self.p[a] = self.p[self.p[a]]
            a = self.p[a]
        return a

    def join(self, a, b):
        self.p[self.find(a)] = self.find(b)


def _where(item):
    return "%s at (%.2f, %.2f)" % (item.label, item.pos[0], item.pos[1])


# -- 1. weak joins -----------------------------------------------------------
def weak_joins(board, items, cfg):
    """A net must stay connected when copper overlaps below min_area are ignored.

    KiCad counts any overlap as a connection, so a via that clips a pad corner
    passes its connectivity test.
    """
    min_area, out = cfg["min_overlap_mm2"], []
    by_net = {}
    for it in items:
        if it.net:
            by_net.setdefault(it.net, []).append(it)
    for net, its in sorted(by_net.items()):
        strong, weak = _Sets(len(its)), []
        for layer in board.cu:
            on = [(i, it.poly(layer)) for i, it in enumerate(its) if layer in it.layers]
            boxes = [kboard.bbox(p) for _, p in on]
            for a in range(len(on)):
                for b in range(a + 1, len(on)):
                    if not kboard.bbox_touch(boxes[a], boxes[b]):
                        continue
                    ar = kboard.overlap_area(on[a][1], on[b][1])
                    if ar >= min_area:
                        strong.join(on[a][0], on[b][0])
                    elif ar > 0:
                        weak.append((on[a][0], on[b][0], layer, ar))
        for a, b, layer, ar in weak:
            if strong.find(a) != strong.find(b):
                out.append(("error", "%s: %s and %s touch by only %.5f mm^2 on %s, and nothing else joins them"
                            % (net, _where(its[a]), _where(its[b]), ar, board.name[layer])))
    return out


# -- 2. keep-outs ------------------------------------------------------------
def keepouts(board, items, cfg):
    """No via, track, pad or pour inside a rule area that prohibits it."""
    out, tol = [], cfg["min_intrusion_mm2"]
    kinds = {"via": "no_via", "track": "no_track", "pad": "no_pad", "fill": "no_pour"}
    for area in board.rule_areas():
        for it in items:
            if not area[kinds[it.kind]]:
                continue
            if it.kind == "pad" and area["owner"] and it.label.startswith("pad %s." % area["owner"]):
                continue
            for layer in area["layers"]:
                if layer in it.layers:
                    ar = kboard.overlap_area(it.poly(layer), area["outline"])
                    if ar > tol:
                        out.append(("error", "%s (%s) intrudes %.4f mm^2 into rule area '%s' on %s"
                                    % (_where(it), it.net or "no net", ar, area["name"], board.name[layer])))
    return out


# -- 3. return vias ----------------------------------------------------------
def return_vias(board, items, cfg):
    """A signal via that changes reference plane needs a ground via close by."""
    out = []
    ref = {board.id[k]: v for k, v in cfg["layer_reference"].items() if k in board.id}
    gnd = [v for v in board.vias if v.GetNetname() in cfg["ground_nets"]]
    waived = {(w["net"], round(w["x"], 2), round(w["y"], 2)): w for w in cfg.get("waivers", [])}
    rows = []
    for v in board.vias:
        net = v.GetNetname()
        if not net or net in cfg["ground_nets"] or _match(cfg["supply_nets"], net):
            continue
        used = board.via_layers(v)
        planes = {ref[l] for l in used if l in ref}
        if len(planes) < 2:
            continue
        p = v.GetPosition()
        d = min(math.hypot(p.x - g.GetPosition().x, p.y - g.GetPosition().y) for g in gnd) / kboard.IU_PER_MM
        rows.append((d, net, kboard.xy(p)))
    rows.sort(reverse=True)
    within = sum(1 for d, _, _ in rows if d <= cfg["max_distance_mm"])
    out.append(("note", "%d signal vias change reference plane; %d have a ground via within %.2f mm; "
                "median %.2f mm, largest %.2f mm"
                % (len(rows), within, cfg["max_distance_mm"],
                   sorted(r[0] for r in rows)[len(rows) // 2] if rows else 0, rows[0][0] if rows else 0)))
    for d, net, pos in rows:
        if d <= cfg["max_distance_mm"]:
            continue
        fast = _match(cfg["fast_nets"], net)
        w = waived.get((net, round(pos[0], 2), round(pos[1], 2)))
        text = "%s via at (%.2f, %.2f): nearest ground via %.2f mm" % (net, pos[0], pos[1], d)
        if w:
            out.append(("note", text + " (waived: %s)" % w["reason"]))
        else:
            out.append(("error" if fast else "note", text + ("" if fast else " (not listed as a fast net)")))
    return out


# -- 3b. same-net loops ------------------------------------------------------
def _on_segment(p, a, c):
    """Distance from p to segment a-c, and the distances along it from a and from c."""
    dx, dy = c[0] - a[0], c[1] - a[1]
    length = math.hypot(dx, dy)
    t = 0.0 if length == 0 else max(0.0, min(1.0, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / length ** 2))
    return math.hypot(p[0] - a[0] - t * dx, p[1] - a[1] - t * dy), t * length, (1 - t) * length


def track_loops(board, items, cfg):
    """Tracks of one net must not close a loop.

    Each net becomes a graph: pads, vias and track ends are the nodes, track
    segments the edges. Every independent cycle is copper that could be removed
    without disconnecting anything, such as a second track from a pad back to the
    trunk the pad already sits on. Zone fills are left out, so a pad joined to a
    pour and also by a track is not reported.
    """
    out, loops = [], []
    waivers = cfg.get("waivers", [])
    nets = board.net_tracks()
    for net, d in sorted(nets.items()):
        if not net:
            continue
        # A track that ends on the body of another one splits it there.
        ends_on = {}
        for l, a, c, _ in d["segs"]:
            ends_on.setdefault(l, []).extend([a, c])
        for pos, _, layers in d["vias"]:
            for l in layers:
                ends_on.setdefault(l, []).append(pos)
        segs = []
        for l, a, c, w in d["segs"]:
            cuts = set()
            for q in ends_on[l]:
                dist, from_a, from_c = _on_segment(q, a, c)
                if dist < w / 2 and from_a > w / 2 and from_c > w / 2:
                    cuts.add(round(from_a, 4))
            length, prev = math.hypot(c[0] - a[0], c[1] - a[1]), a
            for s in sorted(cuts):
                m = (a[0] + s / length * (c[0] - a[0]), a[1] + s / length * (c[1] - a[1]))
                segs.append((l, prev, m, w))
                prev = m
            segs.append((l, prev, c, w))
        # Nodes: segment ends, joined where they coincide, meet a via or lie in a pad.
        ends = [(l, p, w) for l, a, c, w in segs for p in (a, c)]
        nv, npad = len(d["vias"]), len(d["pads"])
        sets = _Sets(len(ends) + nv + npad)
        for i in range(len(ends)):
            for j in range(i + 1, len(ends)):
                if ends[i][0] == ends[j][0] and math.hypot(ends[i][1][0] - ends[j][1][0], ends[i][1][1] - ends[j][1][1]) \
                        <= min(ends[i][2], ends[j][2]) / 2:
                    sets.join(i, j)
        for k, (pos, radius, layers) in enumerate(d["vias"]):
            for i, (l, p, _) in enumerate(ends):
                if l in layers and math.hypot(p[0] - pos[0], p[1] - pos[1]) <= radius:
                    sets.join(len(ends) + k, i)
        for k, (label, layers, pad) in enumerate(d["pads"]):
            for i, (l, p, _) in enumerate(ends):
                if l in layers and board.pad_hit(pad, p):
                    sets.join(len(ends) + nv + k, i)
            for j, (pos, _, vlayers) in enumerate(d["vias"]):
                if set(layers) & set(vlayers) and board.pad_hit(pad, pos):
                    sets.join(len(ends) + nv + k, len(ends) + j)
        adj = {}
        for i in range(len(segs)):
            u, v = sets.find(2 * i), sets.find(2 * i + 1)
            if u != v:  # a segment inside one junction closes nothing
                adj.setdefault(u, []).append((v, i))
                adj.setdefault(v, []).append((u, i))
        # One cycle for every edge that closes a path already found.
        parent, depth, used = {}, {}, set()
        for root in adj:
            if root in parent:
                continue
            parent[root], depth[root], stack = (None, None), 0, [root]
            while stack:
                u = stack.pop()
                for v, e in adj[u]:
                    if e in used:
                        continue
                    used.add(e)
                    if v not in parent:
                        parent[v], depth[v] = (u, e), depth[u] + 1
                        stack.append(v)
                        continue
                    edges, a, c = [e], u, v
                    while a != c:
                        if depth[a] >= depth[c]:
                            edges.append(parent[a][1])
                            a = parent[a][0]
                        else:
                            edges.append(parent[c][1])
                            c = parent[c][0]
                    pts = [p for i in edges for p in segs[i][1:3]]
                    box = (min(p[0] for p in pts), min(p[1] for p in pts), max(p[0] for p in pts), max(p[1] for p in pts))
                    around = sum(math.hypot(segs[i][2][0] - segs[i][1][0], segs[i][2][1] - segs[i][1][1]) for i in edges)
                    pads = sorted({label for label, layers, pad in d["pads"] for i in edges for p in segs[i][1:3]
                                   if segs[i][0] in layers and board.pad_hit(pad, p)})
                    loops.append((net, around, box, sorted({board.name[segs[i][0]] for i in edges}), pads, len(edges)))
    tracks = sum(len(d["segs"]) for d in nets.values())
    out.append(("note", "%d track segments examined; %d same-net loops on %d nets"
                % (tracks, len(loops), len({l[0] for l in loops}))))
    for net, around, box, layers, pads, n in loops:
        text = "%s: loop of %d track segments, %.2f mm round, on %s within (%.2f, %.2f) to (%.2f, %.2f)%s" % (
            net, n, around, " and ".join(layers), box[0], box[1], box[2], box[3],
            ", through " + ", ".join(pads) if pads else "")
        w = next((w for w in waivers if w["net"] == net and box[0] - 0.05 <= w["x"] <= box[2] + 0.05
                  and box[1] - 0.05 <= w["y"] <= box[3] + 0.05), None)
        out.append(("note", text + " (waived: %s)" % w["reason"]) if w else ("error", text))
    return out


# -- 4. width of a copper path -------------------------------------------------
def path_width(board, items, cfg):
    """Widest disc that can travel through a net's copper from one pad to others."""
    out = []
    for path in cfg["paths"]:
        net = path["net"]
        union = board.net_union(items, net)
        ends = {}
        for it in items:
            if it.kind == "pad" and it.net == net:
                ends[it.label[4:]] = it
        missing = [p for p in [path["from"]] + path["to"] if p not in ends]
        if missing:
            out.append(("error", "%s: pads %s are not on this net" % (net, ", ".join(missing))))
            continue
        links = [it for it in items if it.net == net and it.kind in ("via", "pad")]

        def connected(width):
            nodes = [(l, isl) for l, u in union.items() for isl in board.opened(u, width)]
            if not nodes:
                return False
            sets = _Sets(len(nodes))

            def touching(it):
                return [i for i, (l, isl) in enumerate(nodes)
                        if l in it.layers and kboard.overlap_area(it.poly(l), isl) > 0]
            for it in links:
                t = touching(it)
                for i in t[1:]:
                    sets.join(t[0], i)

            def terminal(pad):
                # An end pad is a terminal, not part of the route: a land narrower than the disc
                # (a connector contact, an IC pin) still feeds the copper it overlaps and the
                # copper reached by a via placed in the land.
                hit = set(touching(pad))
                for it in links:
                    if it.kind == "via" and any(l in it.layers and kboard.overlap_area(it.poly(l), pad.poly(l)) > 0
                                                for l in pad.layers):
                        hit |= set(touching(it))
                return {sets.find(i) for i in hit}
            src = terminal(ends[path["from"]])
            return bool(src) and all(terminal(ends[p]) & src for p in path["to"])

        lo, hi = 0.0, path.get("search_max_mm", 4.0)
        if not connected(0.02):
            out.append(("error", "%s: no copper path from %s to %s" % (net, path["from"], ", ".join(path["to"]))))
            continue
        lo = 0.02
        while hi - lo > 0.01:
            mid = (lo + hi) / 2
            lo, hi = (mid, hi) if connected(mid) else (lo, mid)
        level = "error" if lo < path["min_width_mm"] else "note"
        out.append((level, "%s from %s to %s: narrowest point of the widest route is %.2f mm (limit %.2f mm)"
                    % (net, path["from"], ", ".join(path["to"]), lo, path["min_width_mm"])))
    return out


# -- 5. capacitor voltage ------------------------------------------------------
def _volts(text):
    m = re.search(r"([\d.]+)\s*V", text or "")
    return float(m.group(1)) if m else None


def _net_range(cfg, net):
    for pat, rng in cfg["net_voltage"]:
        if re.fullmatch(pat, net):
            return rng
    return None


def cap_voltage(board, parts, cfg):
    """Worst-case voltage across each capacitor against its rating."""
    out, rows = [], []
    pairs = {frozenset(k.split("|")): v for k, v in cfg.get("pair_voltage", {}).items()}
    for p in parts:
        if not re.fullmatch(cfg["ref_pattern"], p["ref"]) or len(p["nets"]) != 2:
            continue
        a, b = sorted(p["nets"].values())
        rating = _volts(p["fields"].get("Voltage")) or _volts(p["fields"].get("Rating"))
        if rating is None:
            out.append(("error", "%s (%s): no voltage rating in its Voltage or Rating field" % (p["ref"], p["value"])))
            continue
        if frozenset((a, b)) in pairs:
            stress = pairs[frozenset((a, b))]
        else:
            ra, rb = _net_range(cfg, a), _net_range(cfg, b)
            if ra is None or rb is None:
                out.append(("error", "%s: net %s has no voltage range in config.json"
                            % (p["ref"], a if ra is None else b)))
                continue
            stress = max(abs(ra[1] - rb[0]), abs(rb[1] - ra[0]))
        rows.append((stress / rating, p["ref"], p["value"], rating, stress, a, b, p["dnp"]))
    rows.sort(reverse=True)
    lim = cfg["max_fraction_of_rating"]
    for frac, ref, value, rating, stress, a, b, dnp in rows:
        if frac > lim + 1e-9:
            out.append(("error", "%s %s rated %.0f V sees up to %.1f V between %s and %s: %.0f %% of rating, limit %.0f %%%s"
                        % (ref, value, rating, stress, a, b, 100 * frac, 100 * lim, " (not fitted)" if dnp else "")))
    if rows:
        top = ", ".join("%s %.0f %%" % (r[1], 100 * r[0]) for r in rows[:5])
        out.append(("note", "%d capacitors checked; highest use of rating: %s" % (len(rows), top)))
    return out


# -- 6. height on the motor face -----------------------------------------------
def heights(board, parts, cfg):
    """Every part on the motor face must be shorter than the gap to the flange."""
    out, limit = [], cfg["gap_mm"] - cfg["min_clearance_mm"]
    n = 0
    for p in parts:
        if p["layer"] != cfg["motor_face_layer"] or _match(cfg.get("ignore_refs", []), p["ref"]):
            continue
        n += 1
        h = None
        m = re.search(r"([\d.]+)", p["fields"].get("Height", ""))
        if m:
            h = float(m.group(1))
        else:
            for pat, val in cfg["footprint_height_mm"]:
                if re.fullmatch(pat, p["footprint"]):
                    h = val
                    break
        tag = " (not fitted)" if p["dnp"] else ""
        if h is None:
            out.append(("error", "%s (%s)%s: height unknown; add a Height field or a config entry"
                        % (p["ref"], p["footprint"], tag)))
        elif h > limit:
            out.append(("error", "%s is %.2f mm tall%s; limit %.2f mm (%.2f mm gap less %.2f mm clearance)"
                        % (p["ref"], h, tag, limit, cfg["gap_mm"], cfg["min_clearance_mm"])))
    out.append(("note", "%d parts on %s checked against %.2f mm" % (n, cfg["motor_face_layer"], limit)))
    return out


# -- 7. parts against the team lists -------------------------------------------
def team_parts(board, parts, cfg, project):
    """Capacitors, resistors and inductors must come from the team lists."""
    listed = set()
    for rel in cfg["lists"]:
        path = (project / rel).resolve()
        if not path.exists():
            return [("error", "team list not found: %s" % rel)]
        with open(path, newline="", encoding="utf-8") as f:
            listed.update(r["MPN"].strip() for r in csv.DictReader(f) if r.get("MPN"))
    for rel in cfg.get("symbol_libraries", []):
        path = (project / rel).resolve()
        if not path.exists():
            return [("error", "team symbol library not found: %s" % rel)]
        listed.update(re.findall(r'\(property\s+"MPN"\s+"([^"]+)"', path.read_text(encoding="utf-8")))
    listed.update(cfg.get("standard_mpns", []))
    out, n, ok, unlisted = [], 0, 0, {}
    exceptions = cfg.get("exceptions", {})
    for p in parts:
        if not re.fullmatch(cfg["ref_pattern"], p["ref"]) or p["no_bom"]:
            continue
        n += 1
        mpn = p["fields"].get("MPN", "").strip()
        if mpn in listed:
            ok += 1
        elif p["ref"] in exceptions or mpn in exceptions:
            out.append(("note", "%s %s (%s): allowed, %s" % (p["ref"], p["value"], mpn or "no MPN",
                                                           exceptions.get(p["ref"]) or exceptions.get(mpn))))
        else:
            unlisted.setdefault((mpn or "no MPN", p["value"]), []).append(p["ref"])
    for (mpn, value), refs in sorted(unlisted.items()):
        out.append(("error", "%s (%s) is not in the team lists: %s" % (mpn, value, ", ".join(refs))))
    out.append(("note", "%d of %d passives are in the team lists" % (ok, n)))
    return out


# -- 8. numbers in the documents -----------------------------------------------
def doc_numbers(cfg, project):
    """Figures quoted in the documents must match what the constants give."""
    c = dict(cfg["constants"])
    src = (project / cfg["speed_limit"]["file"]).read_text(encoding="utf-8")
    m = re.search(cfg["speed_limit"]["regex"], src)
    if not m:
        return [("error", "speed limit not found in %s" % cfg["speed_limit"]["file"])]
    rpm = float(m.group(1))
    w = rpm * 2 * math.pi / 60
    values = {
        "max_rpm": rpm,
        "momentum_mNms": c["rotor_inertia_kgm2"] * w * 1e3,
        "energy_mJ": 0.5 * c["rotor_inertia_kgm2"] * w * w * 1e3,
        "back_emf_V": c["back_emf_mV_per_rpm"] * rpm / 1e3,
        "electrical_Hz": rpm / 60 * c["pole_pairs"],
        "hall_edges_per_s": rpm / 60 * c["pole_pairs"] * 6,
    }
    out = [("note", "from %g rpm: %s" % (rpm, ", ".join("%s = %.4g" % kv for kv in values.items() if kv[0] != "max_rpm")))]
    for claim in cfg["claims"]:
        path = project / claim["file"]
        text = path.read_text(encoding="utf-8") if path.exists() else ""
        found = re.findall(claim["regex"], text)
        if not found:
            out.append(("error", "%s: nothing matches /%s/" % (claim["file"], claim["regex"])))
            continue
        want = values[claim["value"]]
        for f in found:
            got = float((f if isinstance(f, str) else f[0]).replace(",", ""))
            if abs(got - want) > claim.get("tol", 0.01) * abs(want):
                out.append(("error", "%s says %s for %s; the constants give %.4g" % (claim["file"], got, claim["value"], want)))
    return out

