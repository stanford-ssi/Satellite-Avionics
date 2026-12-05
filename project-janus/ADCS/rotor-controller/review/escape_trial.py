"""Finertia Mk 1.2: escape trials for U1's east column and U7's strap pins.

Adds trial tracks and vias to a COPY of the placed board so that DRC can judge
them. Never run it on the project's own Rotor.kicad_pcb: pcbnew.SaveBoard also
rewrites the .kicad_pro beside its output, so keep a copy of that file and put
it back before running DRC.

    KPY=/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3
    $KPY review/escape_trial.py <copy>/Rotor.kicad_pcb <out>/Rotor.kicad_pcb <scenario> [J1 shift in x, mm]
    kicad-cli pcb drc --schematic-parity --severity-all --refill-zones --format json -o drc.json <out>/Rotor.kicad_pcb

Scenarios (KiCad 10.0.0, placement of 2026-12-04, 0.13 mm tracks):
    strap          U7 strap pins, AVDD, OUT_EN, WAKE and FAULT on the motor face
    east_std       nine 0.45/0.30 vias at x 94.50 plus DRV_INHA east between C17's pads
    east_std_tp9   as east_std, with DRV_INHA's via in its own test pad TP9 instead
    east_small     twelve 0.35/0.20 vias at x 94.50 (set min via 0.35 and min hole
                   0.20 in the copy's .kicad_pro first)
    all_std        strap and east_std together
    none           no copper; use with a J1 shift to test the move alone

Results are in DESIGN.md, third review items 6 and 8.
"""
import sys, os, pcbnew
src, dst, scen = sys.argv[1], sys.argv[2], sys.argv[3]
j1dx = float(sys.argv[4]) if len(sys.argv) > 4 else 0.0
b = pcbnew.LoadBoard(src)
MM = pcbnew.FromMM
def P(x, y): return pcbnew.VECTOR2I(MM(x), MM(y))
def net(n):
    for cand in (n, '/Motor control/' + n, '/CAN and housekeeping/' + n, '/Three-phase bridge/' + n):
        ni = b.FindNet(cand)
        if ni is not None and ni.GetNetCode() > 0: return ni
    raise SystemExit('no net ' + n)
LAY = {'F': pcbnew.F_Cu, 'B': pcbnew.B_Cu, 'L3': pcbnew.In2_Cu}
def track(n, layer, pts, w=0.13):
    for a, c in zip(pts, pts[1:]):
        t = pcbnew.PCB_TRACK(b); t.SetStart(P(*a)); t.SetEnd(P(*c)); t.SetWidth(MM(w)); t.SetLayer(LAY[layer]); t.SetNet(net(n)); b.Add(t)
def via(n, x, y, d=0.45, h=0.30):
    v = pcbnew.PCB_VIA(b); v.SetPosition(P(x, y)); v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu)
    try: v.SetWidth(pcbnew.F_Cu, MM(d))
    except TypeError: v.SetWidth(MM(d))
    v.SetDrill(MM(h)); v.SetNet(net(n)); b.Add(v)

if j1dx:
    for fp in b.GetFootprints():
        if fp.GetReference() == 'J1':
            fp.Move(pcbnew.VECTOR2I(MM(j1dx), 0))

PADY = {15: 97.73, 14: 98.13, 13: 98.53, 12: 98.93, 10: 99.73, 9: 100.13, 8: 100.53, 7: 100.93, 5: 101.73, 4: 102.13, 3: 102.53, 2: 102.93}
NET = {15: 'TMP_SCL', 14: 'TMP_SDA', 13: 'WDI', 12: 'HALL_C', 10: 'HALL_B', 9: 'HALL_A', 8: 'DRV_FAULT_N', 7: 'DRV_WAKE', 5: 'DRV_OUT_EN', 4: 'DRV_INHC', 3: 'DRV_INHB', 2: 'DRV_INHA'}
XV = 94.50
def fan(pin, yv, d, h):
    yp = PADY[pin]; dy = yv - yp; xk = 95.20 - abs(dy)
    pts = [(95.79, yp), (95.20, yp)]
    if abs(dy) > 1e-6: pts.append((xk, yv))
    pts.append((XV, yv))
    track(NET[pin], 'F', pts); via(NET[pin], XV, yv, d, h)
def supplies():
    track('VCORE', 'F', [(95.79, 101.33), (96.44, 101.33), (96.44, 102.10), (96.80, 102.46)], 0.13)
    track('+3V3', 'F', [(95.79, 99.33), (96.44, 99.33), (96.44, 98.06), (96.75, 97.75)], 0.13)
    track('+3V3', 'F', [(95.90, 103.33), (95.90, 104.60)], 0.13)

if scen in ('east_std', 'all_std'):
    supplies()
    ys = [98.16 + 0.58 * k for k in range(9)]
    for pin, yv in zip([13, 12, 10, 9, 8, 7, 5, 4, 3], ys): fan(pin, yv, 0.45, 0.30)
    track('DRV_INHA', 'F', [(95.79, 102.95), (97.35, 102.95), (97.62, 103.22), (97.62, 103.35)]); via('DRV_INHA', 97.62, 103.35)
if scen == 'east_std_tp9':          # INHA in its own test pad instead of the east exit
    supplies()
    ys = [97.89 + 0.58 * k for k in range(9)]
    for pin, yv in zip([13, 12, 10, 9, 8, 7, 5, 4, 3], ys): fan(pin, yv, 0.45, 0.30)
    fan(2, 103.11, 0.45, 0.30)
if scen in ('east_small',):
    supplies()
    ys = [97.835 + 0.48 * k for k in range(12)]
    for pin, yv in zip([15, 14, 13, 12, 10, 9, 8, 7, 5, 4, 3, 2], ys): fan(pin, yv, 0.35, 0.20)
if scen in ('strap', 'all_std'):
    track('Net-(U7-SLEW)', 'B', [(101.55, 106.28), (101.55, 105.36)])
    track('DRV_AVDD', 'B', [(101.15, 106.28), (101.15, 105.86), (101.00, 105.71), (101.00, 104.85), (102.08, 104.85), (102.08, 105.71), (101.95, 105.84), (101.95, 106.28)])
    track('DRV_AVDD', 'B', [(101.00, 105.45), (99.45, 105.45), (99.18, 105.72), (99.18, 106.35), (99.00, 106.53), (99.00, 107.30)])
    track('DRV_AVDD', 'B', [(100.22, 107.35), (98.90, 107.35)])
    track('DRV_OUT_EN', 'B', [(100.75, 106.28), (100.75, 106.20), (100.42, 106.20), (100.22, 106.40), (100.22, 106.95), (99.75, 106.95), (99.60, 106.80)])
    via('DRV_OUT_EN', 99.60, 106.80)
    track('DRV_WAKE', 'B', [(102.35, 106.28), (102.35, 106.02), (102.49, 105.88), (104.10, 105.88), (104.60, 105.38)])
    track('DRV_FAULT_N', 'B', [(103.14, 106.55), (103.45, 106.55), (103.75, 106.25), (105.55, 106.25), (105.55, 105.36)])
pcbnew.SaveBoard(dst, b)
print('saved', dst, 'tracks', len(b.GetTracks()))
sys.stdout.flush(); os._exit(0)
