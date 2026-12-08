"""Power and energy returned to VBATT during a braked stop, and what is left for the clamp D1.

Run with Python 3:
    python braking_clamp.py
    python braking_clamp.py --rpm 4000 --current 0.1 0.26 0.29 0.36

Faulhaber's DC-equivalent model, as in DESIGN.md: returned power = E * I - R * I^2 with
E = k_E * n. The stop is integrated with the braking torque and the catalog friction terms
acting on the bare rotor. The motor constants and the board's own draw are those of
load_switch_budget.py; a phase-peak current is converted to its DC equivalent in the same way.

The case examined is a supply path that cannot sink current, so that whatever the board does
not use itself ends in the input capacitors and then in D1. Two bounds are printed: nothing
subtracted, and the logic's typical draw subtracted (on Mk 1.2 the 3.3 V regulator runs from
VBATT). The bridge's own supply current is left out, which overstates the clamp's share.

D1's rating is a steady-state figure for the data sheet's FR-4 pattern in air. Its pulse
rating and its behaviour in vacuum are not modelled. Nothing here is measured.
"""
import argparse
import math

# Motor: Faulhaber 2610T006B, as load_switch_budget.py
R_LL = 6.97               # ohm, phase to phase
K_E = 0.922e-3            # V/rpm
K_Q = 8.0e-3              # N*m per ampere of phase-peak current
K_M = 8.8e-3              # N*m/A, DC-equivalent
C_0, C_V = 0.035e-3, 8.85e-9   # N*m and N*m/rpm, friction
J = 7.9e-7                # kg m^2, bare rotor (7.9 g cm^2)

LOGIC_W = (0.103, 0.183)  # W at the bus, typical low and high, from load_switch_budget.py
C_BANK = (41e-6, 53e-6)   # F on VBATT: at the operating point and nominal
V_BUS = 8.4               # V, charged 2S pack

# D1: onsemi SZMM5Z13VT1G, figures as quoted in DESIGN.md
VZ = (12.4, 14.1)         # V at 5 mA
RZ = 30.0                 # ohm, dynamic impedance
P_25, DERATE = 0.500, 0.004    # W at 25 C and W/C above it


def stop(rpm0, i_pk, own_draw, dt=1e-5):
    i_dc = i_pk * K_Q / K_M
    rpm, t, energy, peak, lasted = rpm0, 0.0, 0.0, 0.0, 0.0
    while rpm > 0:
        net = K_E * rpm * i_dc - R_LL * i_dc ** 2 - own_draw
        if net > 0:
            energy += net * dt
            lasted += dt
            peak = max(peak, net)
        rpm -= (K_Q * i_pk + C_0 + C_V * rpm) / J * dt * 60 / (2 * math.pi)
        t += dt
    return t, energy, peak, lasted


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--rpm", type=float, default=4000.0)
    ap.add_argument("--current", type=float, nargs="+", default=[0.100, 0.26, 0.29, 0.36], help="phase-peak braking current, A")
    a = ap.parse_args()

    w = a.rpm * 2 * math.pi / 60
    e = K_E * a.rpm
    print("Stop from %.0f rpm: %.1f mJ in the rotor, E = %.2f V" % (a.rpm, 0.5 * J * w * w * 1e3, e))
    print("Largest return at this speed, at any current: %.2f W at %.2f A phase peak" % (e * e / (4 * R_LL), e / (2 * R_LL) * K_M / K_Q))
    for c in C_BANK:
        print("Input capacitors, %.0f uF from %.1f V to %.1f V: %.2f mJ" % (c * 1e6, V_BUS, VZ[0], 0.5 * c * (VZ[0] ** 2 - V_BUS ** 2) * 1e3))
    print()
    print("phase peak  stop     subtracted      returned   peak     for      D1 inside its rating up to   D1 voltage at the peak")
    for i_pk in a.current:
        for label, own in (("nothing", 0.0), ("logic %.2f W" % LOGIC_W[0], LOGIC_W[0]), ("logic %.2f W" % LOGIC_W[1], LOGIC_W[1])):
            t, energy, peak, lasted = stop(a.rpm, i_pk, own)
            limit = 25.0 + (P_25 - peak) / DERATE
            vz = VZ[1] + RZ * max(0.0, peak / VZ[1] - 0.005)
            print("%.3f A     %.2f s   %-13s  %5.1f mJ   %.2f W   %.2f s   %5.0f C                       at most %.1f V"
                  % (i_pk, t, label, energy * 1e3, peak, lasted, limit, vz))


if __name__ == "__main__":
    main()
