"""Board access through KiCad's own Python module.

Everything that imports pcbnew is in this file, so the rest of the suite does
not depend on KiCad's scripting interface. KiCad's own polygon engine is used
because it gives the copper exactly as KiCad plots it (pad shapes, track caps,
zone fills). Lengths are returned in millimetres and areas in mm^2.
"""
import pcbnew

IU_PER_MM = 1e6
ARC_ERROR = pcbnew.FromMM(0.002)
ROUND = pcbnew.CORNER_STRATEGY_ROUND_ALL_CORNERS


class Item:
    """One piece of copper: a pad, a track, a via, or one island of a zone fill."""

    def __init__(self, kind, net, label, obj, layers, pos, polys=None):
        self.kind, self.net, self.label, self.obj = kind, net, label, obj
        self.layers, self.pos = layers, pos
        self._polys = polys or {}

    def poly(self, layer):
        if layer not in self._polys:
            p = pcbnew.SHAPE_POLY_SET()
            self.obj.TransformShapeToPolygon(p, layer, 0, ARC_ERROR, pcbnew.ERROR_INSIDE)
            self._polys[layer] = p
        return self._polys[layer]


def mm(v):
    return v / IU_PER_MM


def xy(v):
    return (round(mm(v.x), 3), round(mm(v.y), 3))


def area(poly):
    return poly.Area() / IU_PER_MM ** 2


def bbox(poly):
    b = poly.BBox()
    return (b.GetX(), b.GetY(), b.GetX() + b.GetWidth(), b.GetY() + b.GetHeight())


def bbox_touch(a, b):
    return a[0] <= b[2] and b[0] <= a[2] and a[1] <= b[3] and b[1] <= a[3]


def overlap_area(pa, pb):
    """Area shared by two polygon sets, 0.0 when their bounding boxes miss."""
    if pa.OutlineCount() == 0 or pb.OutlineCount() == 0 or not bbox_touch(bbox(pa), bbox(pb)):
        return 0.0
    c = pcbnew.SHAPE_POLY_SET(pa)
    c.BooleanIntersection(pb)
    return area(c)


class Board:
    def __init__(self, path):
        self.b = pcbnew.LoadBoard(str(path))
        self.cu = list(self.b.GetEnabledLayers().CuStack())
        self.name = {l: self.b.GetLayerName(l) for l in self.cu}
        self.id = {v: k for k, v in self.name.items()}
        tracks = list(self.b.GetTracks())
        self.vias = [t for t in tracks if t.Type() == pcbnew.PCB_VIA_T]
        self.tracks = [t for t in tracks if t.Type() != pcbnew.PCB_VIA_T]
        self.footprints = sorted(self.b.GetFootprints(), key=lambda f: f.GetReference())
        self.pads = [p for f in self.footprints for p in f.Pads()]

    # -- copper items ------------------------------------------------------
    def pad_label(self, p):
        return "%s.%s" % (p.GetParentFootprint().GetReference(), p.GetNumber())

    def items(self):
        """All copper items, including each island of each zone fill."""
        out = []
        for p in self.pads:
            layers = [l for l in self.cu if p.IsOnLayer(l)]
            if layers and p.GetAttribute() != pcbnew.PAD_ATTRIB_NPTH:  # an unplated hole carries no copper
                out.append(Item("pad", p.GetNetname(), "pad " + self.pad_label(p), p, layers, xy(p.GetPosition())))
        for t in self.tracks:
            out.append(Item("track", t.GetNetname(), "track on %s" % self.name[t.GetLayer()], t,
                            [t.GetLayer()], xy(t.GetStart())))
        for v in self.vias:
            layers = [l for l in self.cu if v.IsOnLayer(l)]
            out.append(Item("via", v.GetNetname(), "via", v, layers, xy(v.GetPosition())))
        for z in self.b.Zones():
            if z.GetIsRuleArea():
                continue
            for l in self.cu:
                if not z.IsOnLayer(l):
                    continue
                fill = pcbnew.SHAPE_POLY_SET(z.GetFilledPolysList(l))
                fill.Unfracture()
                for i in range(fill.OutlineCount()):
                    isl = fill.UnitSet(i)
                    c = isl.BBox().GetCenter()
                    out.append(Item("fill", z.GetNetname(), "fill '%s' on %s" % (z.GetZoneName(), self.name[l]),
                                    z, [l], xy(c), {l: isl}))
        return out

    # -- rule areas --------------------------------------------------------
    def rule_areas(self):
        """Board-level and footprint-level rule areas with their prohibitions."""
        out = []
        zones = [(z, None) for z in self.b.Zones()] + [(z, f) for f in self.footprints for z in f.Zones()]
        for z, owner in zones:
            if not z.GetIsRuleArea():
                continue
            out.append({
                "name": z.GetZoneName() or "(unnamed)",
                "owner": owner.GetReference() if owner else None,
                "layers": [l for l in self.cu if z.IsOnLayer(l)],
                "outline": pcbnew.SHAPE_POLY_SET(z.Outline()),
                "no_via": z.GetDoNotAllowVias(), "no_track": z.GetDoNotAllowTracks(),
                "no_pad": z.GetDoNotAllowPads(), "no_pour": z.GetDoNotAllowZoneFills(),
            })
        return out

    # -- vias ----------------------------------------------------------------
    def via_layers(self, via):
        """Layers on which a via actually joins a track or surface pad of its net."""
        net, pos, used = via.GetNetname(), via.GetPosition(), set()
        for t in self.tracks:
            if t.GetNetname() == net and (via.HitTest(t.GetStart()) or via.HitTest(t.GetEnd()) or t.HitTest(pos)):
                used.add(t.GetLayer())
        for p in self.pads:
            if p.GetNetname() == net and p.HitTest(pos):
                used.update(l for l in self.cu if p.IsOnLayer(l))
        return used

    # -- tracks as a graph ---------------------------------------------------
    def net_tracks(self):
        """Per net: track segments, vias and pads, in millimetres, for graph checks.

        An arc is given by its end points, which is enough for connectivity.
        """
        out = {}
        for t in self.tracks:
            s, e = t.GetStart(), t.GetEnd()
            n = out.setdefault(t.GetNetname(), {"segs": [], "vias": [], "pads": []})
            n["segs"].append((t.GetLayer(), (mm(s.x), mm(s.y)), (mm(e.x), mm(e.y)), mm(t.GetWidth())))
        for v in self.vias:
            if v.GetNetname() in out:
                p = v.GetPosition()
                layers = [l for l in self.cu if v.IsOnLayer(l)]
                out[v.GetNetname()]["vias"].append(((mm(p.x), mm(p.y)), mm(v.GetWidth(layers[0])) / 2.0, layers))
        for p in self.pads:
            if p.GetNetname() in out and p.GetAttribute() != pcbnew.PAD_ATTRIB_NPTH:
                out[p.GetNetname()]["pads"].append((self.pad_label(p), [l for l in self.cu if p.IsOnLayer(l)], p))
        return out

    @staticmethod
    def pad_hit(pad, pos_mm):
        return pad.HitTest(pcbnew.VECTOR2I(pcbnew.FromMM(pos_mm[0]), pcbnew.FromMM(pos_mm[1])))

    # -- width of a copper path ---------------------------------------------
    def net_union(self, items, net):
        """Union of a net's copper on each layer, with its holes.

        BooleanAdd returns each outline with its holes. Unfracture() must not be
        called on that result: it rebuilds a polygon from its outline alone, so
        the clearance holes that foreign vias cut in a pour would be filled.
        """
        u = {}
        for it in items:
            if it.net != net:
                continue
            for l in it.layers:
                u.setdefault(l, pcbnew.SHAPE_POLY_SET()).BooleanAdd(it.poly(l))
        return u

    @staticmethod
    def opened(poly, width_mm):
        """The regions of a shape that a disc of the given diameter can travel in.

        One region per connected set of disc centres. Each is grown back on its
        own: grown together, the regions on either side of a neck narrower than
        the disc can overlap again and would read as one.
        """
        r = pcbnew.FromMM(width_mm / 2.0)
        p = pcbnew.SHAPE_POLY_SET(poly)
        p.Deflate(r, ROUND, ARC_ERROR)
        regions = []
        for i in range(p.OutlineCount()):
            region = p.UnitSet(i)
            region.Inflate(r, ROUND, ARC_ERROR)
            regions.append(region)
        return regions

    # -- parts ---------------------------------------------------------------
    def parts(self):
        out = []
        for f in self.footprints:
            fields = {x.GetName(): x.GetText() for x in f.GetFields()}
            out.append({
                "ref": f.GetReference(), "value": f.GetValue(),
                "footprint": str(f.GetFPID().GetUniStringLibId()),
                "layer": self.name.get(f.GetLayer(), "?"),
                "dnp": bool(f.IsDNP()), "no_bom": bool(f.IsExcludedFromBOM()),
                "fields": fields,
                "nets": {p.GetNumber(): p.GetNetname() for p in f.Pads()},
            })
        return out
