#!/usr/bin/env python3
"""Draw the layout-critical connections of the Finertia board over its placement, and list their lengths.

Run:  python3 review/critical_nets.py            (from the project folder; needs matplotlib and KiCad)
      python3 review/critical_nets.py --board other.kicad_pcb --out some/prefix

The board is only read.  KiCad's own Python reads it; set KICAD_PYTHON if KiCad is not in /Applications.

Three kinds of connection are drawn.  Which pins and nets belong to each is entered by hand below.

  loop     A capacitor and the pins it feeds.  A current step di/dt through the loop's inductance L
           gives a voltage L*di/dt, and L grows with the area the loop encloses.  On this board a
           ground plane lies 0.1 mm under each outer layer, so the return flows in the plane under
           the outgoing track and the area is (length on the surface) x (height to the plane).
           The length that counts is therefore the surface path: supply pin, through the capacitor,
           to its ground pad, where a via drops to the plane.  For the three switched-power loops
           that path carries a number, and the return is dotted to the power-ground pin to show
           where the plane current runs; its length in plan is in the table but is not a figure of
           merit.  A capacitor on the other face adds the board's thickness to the path.
  switch   A node that swings a supply voltage in nanoseconds.  It drives a current C*dV/dt into
           whatever its copper faces, so its copper should be small and away from quiet nodes.
  quiet    A node with a high source impedance or a small signal.  The same capacitance is what
           couples a switch node into it, so its copper should be small too.

Lengths are straight lines between pad centres in plan.  They bound what routing can achieve from
below and say nothing about the route.  A connection between the two faces also crosses the board.
"""
import argparse, csv, json, math, os, subprocess, sys, tempfile

DUMP = r'''
import json, os, sys
import pcbnew
mm = pcbnew.ToMM
b = pcbnew.LoadBoard(sys.argv[1])
out = []
for f in b.GetFootprints():
    cy = f.GetCourtyard(pcbnew.B_CrtYd if f.IsFlipped() else pcbnew.F_CrtYd)
    poly = []
    if cy.OutlineCount():
        o = cy.Outline(0)
        poly = [(mm(o.CPoint(j).x), mm(o.CPoint(j).y)) for j in range(o.PointCount())]
    pads = []
    for p in f.Pads():
        bb = p.GetBoundingBox()
        pads.append(dict(n=p.GetNumber(), x=mm(p.GetPosition().x), y=mm(p.GetPosition().y),
                         box=[mm(bb.GetLeft()), mm(bb.GetTop()), mm(bb.GetRight()), mm(bb.GetBottom())],
                         net=p.GetNetname(), npth=p.GetAttribute() == pcbnew.PAD_ATTRIB_NPTH,
                         pth=p.GetAttribute() == pcbnew.PAD_ATTRIB_PTH, drill=mm(p.GetDrillSize().x),
                         round=p.GetShape(pcbnew.F_Cu) == pcbnew.PAD_SHAPE_CIRCLE))
    out.append(dict(ref=f.GetReference(), side='B' if f.IsFlipped() else 'F', x=mm(f.GetPosition().x),
                    y=mm(f.GetPosition().y), value=f.GetValue(), dnp=f.IsDNP(), cy=poly, pads=pads))
json.dump(out, open(sys.argv[2], 'w'))
sys.stdout.flush(); os._exit(0)
'''

# ---------------------------------------------------------------------------------------------------
# What is critical.  Pin numbers and net names are this board's; the reason is beside each entry.

# Switched-power loops: (IC, capacitors, supply pins, return pins, what it is)
POWER_LOOPS = [
    ('U10', ['C40', 'C41', 'C42'], ['13', '14'], ['8', '9'],
     '3.3 V regulator input. The high-side switch draws the load current in pulses from these capacitors; it returns through PGND'),
    ('U7', ['C53', 'C25', 'C26'], ['8'], ['9'],
     'Bridge supply. Each PWM edge moves the phase current between VM and PGND'),
    ('U1', ['C5'], ['49'], ['47'],
     'RP2350 core regulator input, VREG_VIN to VREG_PGND'),
]
# Supply and reference pins.  Each is joined to the nearest capacitor on its net, counting a capacitor on
# the other face as THROUGH_BOARD_MM further away.  The return is not drawn: it flows in the ground plane
# under the link, and for U1 it ends at the exposed pad.
BYPASS = {
    'U1': ['1', '11', '20', '30', '38', '45', '44', '53', '54', '6', '23', '39', '46'],   # IOVDD, ADC_AVDD, USB_OTP_VDD, QSPI_IOVDD, DVDD, VREG_AVDD
    'U7': ['7', '17', '2', '6'],      # VIN_AVDD, AVDD, CSAREF, charge pump
    'U10': ['3'],                     # VREG5, the gate-drive supply
    'U8': ['6'], 'U9': ['6'], 'U2': ['8'], 'U4': ['3'], 'U5': ['4'], 'U6': ['8'],
    'U11': ['1', '5'],
}
# Whole nets, by the last part of the net name: name on the figure and the reason.
SWITCH_NETS = {
    'SW': ('SW', 'U10 switch node, 0 V to the bus voltage at about 700 kHz'),
    'Net-(U10-VBST)': ('VBST', 'bootstrap, rides on the switch node'),
    'Net-(U1-VREG_LX)': ('LX', 'RP2350 core regulator switch node'),
    'PHASE_A_SW': ('OUTA', 'bridge output A before its shunt'),
    'PHASE_C_SW': ('OUTC', 'bridge output C before its shunt'),
    'PHASE_A': ('leg A', 'bridge leg A after its shunt, to the ribbon'),
    'PHASE_B': ('leg B', 'bridge output B, to the ribbon'),
    'PHASE_C': ('leg C', 'bridge leg C after its shunt, to the ribbon'),
}
QUIET_NETS = {
    'FB': ('FB', 'regulator feedback, 73.2 k and 22.1 k divider'),
    'Net-(U10-SS)': ('SS', 'soft-start capacitor, charged by microamperes'),
    'Net-(U1-XIN)': ('XIN', 'crystal'),
    'Net-(U1-XOUT)': ('XOUT', 'crystal drive before R3'),
    'Net-(C4-Pad1)': ('XTAL', 'crystal after R3'),
    'ISENSE_A': ('ADC A', 'ADC input after 330 ohm'),
    'ISENSE_B': ('ADC B', 'ADC input after 330 ohm'),
    'ISENSE_C': ('ADC C', 'ADC input after 330 ohm'),
    'VM_SENSE': ('VM sense', 'ADC input from the bus divider, 1.95 k source'),
}
COL = dict(power='#c0392b', bypass='#e67e22', switch='#7d3c98', quiet='#1f77b4')
TINT = dict(power='#e6a8a1', bypass='#f3c897', switch='#c9a9d8', quiet='#a5c8e4')
# What a hop to the other face costs, as surface track of equal inductance.  Estimate, not measured:
# a 0.2 to 0.3 mm track 0.1164 mm over a plane is 0.26 to 0.32 nH/mm (Hammerstad microstrip, er 4.16);
# a supply via and a ground via 0.8 mm apart, 0.3 mm barrels, over the 1.37 mm between L2 and L5 are
# (mu0 * 1.37 mm / pi) * acosh(0.8 / 0.3) = 0.90 nH.  0.90 / 0.3 = 3 mm.
THROUGH_BOARD_MM = 3.0
LABEL_FROM_MM = 2.0     # a capacitor link or return is labelled with its length from here up
# Where the automatic label position collides: (net, face) -> board x, board y
LABEL_AT = {
    ('ISENSE_A', 'F'): (90.02, 101.33), ('ISENSE_B', 'F'): (90.02, 101.75), ('ISENSE_C', 'F'): (90.02, 102.17), ('VM_SENSE', 'F'): (90.22, 102.60),
    ('ISENSE_A', 'B'): (89.05, 100.25), ('ISENSE_B', 'B'): (90.75, 101.68), ('ISENSE_C', 'B'): (89.05, 105.05),
    ('PHASE_A_SW', 'B'): (104.95, 110.78), ('PHASE_C_SW', 'B'): (97.35, 110.78),
}

# ---------------------------------------------------------------------------------------------------

def read_board(board):
    py = os.environ.get('KICAD_PYTHON')
    if not py:
        mac = '/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3'
        py = mac if os.access(mac, os.X_OK) else 'python3'
    with tempfile.TemporaryDirectory() as d:
        out = os.path.join(d, 'geom.json')
        subprocess.run([py, '-c', DUMP, board, out], check=True, stderr=subprocess.DEVNULL)
        return json.load(open(out))


def short(net):
    return net.split('/')[-1]


def dist(a, b):
    return math.hypot(a['x'] - b['x'], a['y'] - b['y'])


def gap(a, b):
    """Distance between the nearest edges of two pads' boxes in plan, 0 if they overlap."""
    dx = max(a['box'][0] - b['box'][2], b['box'][0] - a['box'][2], 0)
    dy = max(a['box'][1] - b['box'][3], b['box'][1] - a['box'][3], 0)
    return math.hypot(dx, dy)


class Board:
    def __init__(self, g):
        self.g = g
        self.pad = {}
        for f in g:
            for p in f['pads']:
                if p['npth'] or p['n'] == '':
                    continue
                p['ref'], p['side'], p['dnp'] = f['ref'], ('FB' if p['pth'] else f['side']), f['dnp']
                p['name'] = f['ref'] + '.' + p['n']
                self.pad[(f['ref'], p['n'])] = p
        self.by_ref = {f['ref']: f for f in g}

    def pads_of(self, ref):
        return [p for (r, n), p in self.pad.items() if r == ref]

    def links(self):
        """Capacitor links.  Each is a dict: cls, ic, pin, cap pad, supply length, return pad, return length."""
        out = []

        def add(cls, ic, pin, cpad, ret_pins, why):
            other = ret = None
            if ret_pins:
                other = [p for p in self.pads_of(cpad['ref']) if p is not cpad][0]
                ret = min((self.pad[(ic, n)] for n in ret_pins if self.pad[(ic, n)]['net'] == other['net']), key=lambda p: dist(p, other))
            out.append(dict(cls=cls, ic=ic, pin=pin, cap=cpad, other=other, ret=ret, why=why, d=dist(pin, cpad), g=gap(pin, cpad),
                            rc=None if ret is None else dist(ret, other), path=None if ret is None else dist(pin, cpad) + dist(cpad, other)))

        for ic, caps, pins, rets, why in POWER_LOOPS:
            for c in caps:
                for cpad in self.pads_of(c):
                    cands = [self.pad[(ic, n)] for n in pins if self.pad[(ic, n)]['net'] == cpad['net']]
                    if cands:
                        add('power', ic, min(cands, key=lambda p: dist(p, cpad)), cpad, rets, why)
                        break
        for ic, pins in BYPASS.items():
            for n in pins:
                pin = self.pad[(ic, n)]
                cands = [p for p in self.pad.values() if p['ref'][0] == 'C' and p['ref'][1:].isdigit() and not p['dnp'] and p['net'] == pin['net']]
                if not cands:
                    print('!! no capacitor on the net of %s.%s' % (ic, n))
                    continue
                add('bypass', ic, pin, min(cands, key=lambda p: dist(p, pin) + (0 if p['side'] == pin['side'] else THROUGH_BOARD_MM)), None, '')
        return out

    def idle_capacitors(self, links):
        """Fitted capacitors with a pad on a supply net that no listed pin took as its nearest."""
        supply = {l['pin']['net'] for l in links}
        used = {l['cap']['ref'] for l in links}
        return sorted({p['ref'] for p in self.pad.values() if p['ref'][0] == 'C' and p['ref'][1:].isdigit() and not p['dnp']
                       and p['net'] in supply and p['ref'] not in used}, key=lambda r: int(r[1:]))

    def nets(self):
        """Whole critical nets: cls, label, why, pads, minimum-spanning-tree edges and length."""
        out = []
        for cls, table in (('switch', SWITCH_NETS), ('quiet', QUIET_NETS)):
            for key, (label, why) in table.items():
                pads = [p for p in self.pad.values() if short(p['net']) == key and not p['dnp']]
                if len(pads) < 2:
                    print('!! net %s has fewer than two fitted pads' % key)
                    continue
                tree, rest, edges = [pads[0]], pads[1:], []
                while rest:
                    d, a, b = min(((dist(a, b), a, b) for a in tree for b in rest), key=lambda t: t[0])
                    edges.append((a, b, d)); tree.append(b); rest.remove(b)
                out.append(dict(cls=cls, key=key, label=label, why=why, pads=pads, edges=edges, length=sum(e[2] for e in edges)))
        return out


def faces(a, b):
    return 'one face' if set(a['side']) & set(b['side']) else 'through the board'


def report(board, links, nets, path):
    rows = []
    for l in links:
        rows.append(dict(kind='power loop' if l['cls'] == 'power' else 'bypass', item='%s to %s' % (l['pin']['name'], l['cap']['name']),
                         value=board.by_ref[l['cap']['ref']]['value'], centres_mm='%.2f' % l['d'], gap_mm='%.2f' % l['g'], faces=faces(l['pin'], l['cap']),
                         surface_path_mm='' if l['path'] is None else '%.2f' % l['path'],
                         return_to='' if l['ret'] is None else l['ret']['name'],
                         return_mm='' if l['ret'] is None else '%.2f' % l['rc'],
                         return_faces='' if l['ret'] is None else faces(l['other'], l['ret'])))
    for n in nets:
        f = 'one face' if len({p['side'] for p in n['pads'] if p['side'] != 'FB'}) < 2 else 'both faces'
        rows.append(dict(kind='switch node' if n['cls'] == 'switch' else 'quiet node', item=n['key'], value='%d pads' % len(n['pads']),
                         centres_mm='%.2f' % n['length'], gap_mm='', faces=f, surface_path_mm='', return_to='', return_mm='', return_faces=''))
    with open(path, 'w', newline='') as fh:
        w = csv.DictWriter(fh, fieldnames=list(rows[0]))
        w.writeheader(); w.writerows(rows)
    for kind in ('power loop', 'bypass', 'switch node', 'quiet node'):
        print('\n' + kind)
        for r in sorted((r for r in rows if r['kind'] == kind), key=lambda r: -float(r['centres_mm'])):
            ret = '' if not r['return_to'] else '   surface path %s mm; plane return to %s %s mm in plan' % (r['surface_path_mm'], r['return_to'], r['return_mm'])
            print('  %-34s %-8s %5s mm  %-17s%s' % (r['item'], r['value'], r['centres_mm'], r['faces'], ret))
    print('\nCapacitors on those supply nets that are no listed pin\'s nearest: ' + ', '.join(
        '%s %s' % (r, board.by_ref[r]['value']) for r in board.idle_capacitors(links)))
    print('\nNearest approach of each quiet node to a switching node (pad edge to pad edge in plan)')
    sw = [(p, n) for n in nets if n['cls'] == 'switch' for p in n['pads']]
    for q in (n for n in nets if n['cls'] == 'quiet'):
        for same, where in ((True, 'same face'), (False, 'other face, ground planes between')):
            pairs = [(gap(a, b), a, b, n) for a in q['pads'] for b, n in sw if bool(set(a['side']) & set(b['side'])) == same]
            if pairs:
                g, a, b, n = min(pairs, key=lambda t: t[0])
                print('  %-18s %5.2f mm  %s to %s on %s, %s' % (q['key'], g, a['name'], b['name'], short(n['key']), where))

def draw(board, links, nets, side, path, title):
    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    from matplotlib.patches import Rectangle, Circle, Polygon, FancyBboxPatch
    from matplotlib.lines import Line2D
    mirror = side == 'B'
    X = (lambda x: 200 - x) if mirror else (lambda x: x)
    fig, ax = plt.subplots(figsize=(13, 13.4), dpi=130)
    ax.add_patch(FancyBboxPatch((88.5, 88.5), 23, 23, boxstyle='round,pad=1.5,rounding_size=1.5', fc='#fdfdfb', ec='k', lw=1.2))
    ax.add_patch(Circle((100, 100), 3.2, fc='white', ec='k', lw=1.2))

    # which class each pad belongs to, for its tint; and which parts take part
    tint, part = {}, set()
    for n in nets:
        for p in n['pads']:
            tint[p['name']] = n['cls']; part.add(p['ref'])
    for l in links:
        for p in (l['pin'], l['cap']):
            tint.setdefault(p['name'], l['cls']); part.add(p['ref'])
        if l['cls'] == 'power':
            tint[l['pin']['name']] = tint[l['cap']['name']] = 'power'

    def on(p):
        return side in p['side']

    for f in board.g:
        for p in f['pads']:
            if p['npth']:
                ax.add_patch(Circle((X(p['x']), p['y']), p['drill'] / 2, fc='white', ec='#888', lw=0.6))
    for f in board.g:
        if f['ref'] == 'M1':
            continue
        here = f['side'] == side or any(p.get('pth') for p in f['pads'])
        if not here:
            continue
        if f['cy'] and f['side'] == side:
            ax.add_patch(Polygon([(X(x), y) for x, y in f['cy']], closed=True, fc='none', ec='#8a8a8a' if f['ref'] in part else '#c4c4c4',
                                 lw=0.5, ls='--' if f['dnp'] else '-'))
        for p in f['pads']:
            if p['npth'] or p['n'] == '':
                continue
            x0, y0, x1, y1 = p['box']
            a, b = sorted((X(x0), X(x1)))
            cls = tint.get(f['ref'] + '.' + p['n'])
            fc = TINT[cls] if cls else ('#cfcfcf' if short(p['net']) == 'GND' else '#e9e9e9')
            if p['round']:
                ax.add_patch(Circle((X(p['x']), p['y']), (x1 - x0) / 2, fc=fc, ec='none'))
            else:
                ax.add_patch(Rectangle((a, y0), b - a, y1 - y0, fc=fc, ec='none'))
        if f['side'] == side and f['cy']:
            xs = [X(x) for x, y in f['cy']]; ys = [y for x, y in f['cy']]
            w, h = max(xs) - min(xs), max(ys) - min(ys)
            big = min(w, h) > 2.2
            ax.text((min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2, f['ref'], ha='center', va='center', zorder=6,
                    fontsize=8 if big else 5.0, rotation=90 if (h > w * 1.3 and not big) else 0,
                    color='k' if f['ref'] in part else '#9a9a9a', fontweight='bold' if big else 'normal')

    def seg(a, b, cls, lw, far=None, ls='-'):
        """A line from a to b; `far` is the end that lies on the other face, drawn as a ring."""
        ax.plot([X(a[0]), X(b[0])], [a[1], b[1]], color=COL[cls], lw=lw, ls=ls, solid_capstyle='round', zorder=4)
        if far is not None:
            ax.add_patch(Circle((X(far[0]), far[1]), 0.16, fc='white', ec=COL[cls], lw=0.9, zorder=5))

    def tag(x, y, text, cls, size=5.6):
        ax.text(X(x), y, text, ha='center', va='center', fontsize=size, color=COL[cls], zorder=7,
                bbox=dict(boxstyle='round,pad=0.12', fc='white', ec='none', alpha=0.85))

    def link(a, b, cls, lw, ls='-'):
        if not (on(a) or on(b)):
            return False
        through = not (on(a) and on(b))
        far = None if not through else ((b['x'], b['y']) if on(a) else (a['x'], a['y']))
        seg((a['x'], a['y']), (b['x'], b['y']), cls, lw, far, (0, (2.2, 1.6)) if through else ls)
        return True

    for l in links:
        lw = 2.6 if l['cls'] == 'power' else 1.5
        shown = link(l['pin'], l['cap'], l['cls'], lw)
        r, o = l['ret'], l['other']
        if r is None:
            if shown and l['d'] >= LABEL_FROM_MM:
                tag((l['pin']['x'] + l['cap']['x']) / 2, (l['pin']['y'] + l['cap']['y']) / 2, '%.1f' % l['d'], l['cls'])
            continue
        if on(o):       # through the capacitor to its ground pad, where the current drops to the plane
            seg((l['cap']['x'], l['cap']['y']), (o['x'], o['y']), l['cls'], lw)
            ax.add_patch(Circle((X(o['x']), o['y']), 0.17, fc=COL[l['cls']], ec='white', lw=0.6, zorder=6))
            dx, dy = o['x'] - l['cap']['x'], o['y'] - l['cap']['y']
            k = 0.55 / math.hypot(dx, dy)
            tag(o['x'] + k * dx, o['y'] + k * dy, '%.1f' % l['path'], l['cls'], 5.6)
        if on(r) or on(o):
            ax.plot([X(o['x']), X(r['x'])], [o['y'], r['y']], color=COL[l['cls']], lw=0.8, alpha=0.55, ls=(0, (0.8, 1.6)), zorder=3, dash_capstyle='round')
    for n in nets:
        drawn = [e for e in n['edges'] if link(e[0], e[1], n['cls'], 2.0)]
        if drawn:
            a, b, d = max(drawn, key=lambda e: e[2])
            x, y = LABEL_AT.get((n['key'], side), ((a['x'] + b['x']) / 2, (a['y'] + b['y']) / 2))
            tag(x, y, '%s %.1f' % (n['label'], n['length']), n['cls'], 5.8)

    ax.set_xlim(86.5, 113.5); ax.set_ylim(113.5, 86.5); ax.set_aspect('equal')
    ax.set_xticks(range(87, 114, 2)); ax.set_yticks(range(87, 114, 2))
    if mirror:
        ax.set_xticklabels([str(200 - t) for t in range(87, 114, 2)])
    ax.set_xlabel('board x, mm' + (' (mirrored: this is the view from the motor side)' if mirror else '')); ax.set_ylabel('board y, mm')
    ax.grid(True, lw=0.2, color='#ccc'); ax.set_title(title, fontsize=12)
    keys = [Line2D([0], [0], color=COL['power'], lw=2.6, marker='o', mfc=COL['power'], mec='white', ms=6, markevery=[1]),
            Line2D([0], [0], color=COL['power'], lw=0.8, alpha=0.55, ls=(0, (0.8, 1.6))),
            Line2D([0], [0], color=COL['bypass'], lw=1.5),
            Line2D([0], [0], color=COL['switch'], lw=2.0), Line2D([0], [0], color=COL['quiet'], lw=2.0),
            Line2D([0], [0], color='#555', lw=1.5, ls=(0, (2.2, 1.6)), marker='o', mfc='white', mec='#555', ms=5, markevery=[1])]
    names = ['switched-power loop on the surface: supply pin, through the capacitor, to its ground via',
             'that loop\'s return in the ground plane, drawn in plan to the power-ground pin',
             'bypass capacitor to the pin it feeds: low inductance',
             'switching node: small copper, away from the blue nodes', 'high-impedance or sensing node: small copper',
             'dashed with a ring: the far end is on the other face']
    ax.legend(keys, names, loc='upper center', bbox_to_anchor=(0.5, -0.045), ncol=2, fontsize=8, frameon=False, handlelength=3.2)
    fig.text(0.5, 0.012, 'Numbers are straight-line millimetres between pad centres in plan; a net shows the total over its pads. '
             'A red number is the whole surface path; an orange link under %.0f mm carries none.' % LABEL_FROM_MM, ha='center', fontsize=8, color='#444')
    fig.tight_layout(rect=(0, 0.02, 1, 1)); fig.savefig(path); plt.close(fig)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--board', default=os.path.join(here, '..', 'Rotor.kicad_pcb'))
    ap.add_argument('--out', default=os.path.join(here, 'Finertia-Mk1.2-critical-nets'), help='output prefix')
    a = ap.parse_args()
    board = Board(read_board(os.path.abspath(a.board)))
    links, nets = board.links(), board.nets()
    report(board, links, nets, a.out + '.csv')
    draw(board, links, nets, 'F', a.out + '-shaft-face.png', 'Finertia Mk 1.2, layout-critical connections on the shaft face (F.Cu). Unrouted: lines join pads, they are not tracks.')
    draw(board, links, nets, 'B', a.out + '-motor-face.png', 'Finertia Mk 1.2, layout-critical connections on the motor face (B.Cu), seen from the motor.')


if __name__ == '__main__':
    main()
