#!/usr/bin/env python3
"""Finertia Mk 1.1: bridge-supply ripple, switch-on transient and input-filter options.

Analytical estimate only. Nothing here has been measured.

Circuit (VBATT net of the Mk 1.1 schematic, drawn as MOTOR_VM before 2026-12-01):

    source --- R_src --- harness (R_h, L_h) --- [optional series L_f, R_f] ---+--- bridge
                                                                              |
                                                              C24 (22 uF, ESR) || C25+C26 (0.2 uF)

Inputs and where they come from
  C24      22 uF +/-20 %, ESR 100 mOhm maximum at 100 kHz   KEMET T521B226M025ATE100 data sheet
  C25,C26  100 nF each, X7R 50 V                            BOM; DC-bias loss at 8.4 V neglected
  contact  20 mOhm initial per Gecko contact                Harwin C12515
  L_f      3.3 uH, 140 mOhm maximum, Isat 2.4 A             Abracon AOTA-B201610S3R3-101-T (same part as L1)
  harness  0.30 m of 26 AWG twisted pair                    ASSUMED: length is not defined yet
           0.134 Ohm/m per conductor, 0.7 uH/m loop         ASSUMED handbook values, plus 0.1 uH stray
  R_src    0.15 Ohm (EPS switch plus 2S battery)            ASSUMED: no EPS switch has been chosen
           0.02 Ohm for a stiff bench supply                ASSUMED
  I_pk     phase peak current                               0.10 A firmware limit today, 0.20 A intended,
                                                            0.39 A winding thermal limit (DESIGN.md)

Ripple bound. The bridge draws its supply current as pulses whose height never exceeds the phase
peak current I_pk. A rectangular pulse train of height I and duty D has an AC component of
I*sqrt(D*(1-D)) rms, which is at most I/2. I_pk/2 is used as the upper bound on the AC current
the bridge injects, placed at the carrier (40 kHz) and at twice the carrier (80 kHz).
"""
import cmath
import math

V_BUS = 8.4
C24, ESR = 22e-6, 0.100
C_CER = 0.2e-6
L_HARNESS = 0.30 * 0.7e-6 + 0.1e-6
R_HARNESS = 2 * 0.30 * 0.134 + 0.020 + 0.010  # out and back, one supply contact, two ground contacts
SOURCES = {"EPS (assumed 0.15 Ohm)": 0.15, "stiff bench supply": 0.02}
FILTERS = {
    "none (Mk 1.1)": (0.0, 0.0),
    "3.3 uH, 0.14 Ohm": (3.3e-6, 0.140),
    "0.47 Ohm resistor": (0.0, 0.47),
}
CURRENTS = (0.10, 0.20, 0.39)


def z_cap(f):
    w = 2 * math.pi * f
    z24 = ESR + 1 / (1j * w * C24)
    zc = 1 / (1j * w * C_CER)
    return z24 * zc / (z24 + zc)


def split(f, r_src, l_f, r_f):
    """Fraction of bridge ripple current that flows in the harness, and impedance seen by the bridge."""
    w = 2 * math.pi * f
    z_s = r_src + R_HARNESS + r_f + 1j * w * (L_HARNESS + l_f)
    z_c = z_cap(f)
    return abs(z_c / (z_c + z_s)), abs(z_c * z_s / (z_c + z_s))


def step(r_src, l_f, r_f, t_end=400e-6, dt=2e-9):
    """Ideal step of V_BUS applied at the source. Returns peak VM and peak inrush current."""
    r = r_src + R_HARNESS + r_f
    l = L_HARNESS + l_f
    i = v24 = vn = 0.0  # inductor current, C24 internal voltage, VM node voltage
    v_pk = i_pk = 0.0
    for _ in range(int(t_end / dt)):
        i += dt * (V_BUS - r * i - vn) / l
        i24 = (vn - v24) / ESR
        vn += dt * (i - i24) / C_CER
        v24 += dt * i24 / C24
        v_pk, i_pk = max(v_pk, vn), max(i_pk, i)
    return v_pk, i_pk


def z_out_peak(r_src, l_f, r_f):
    """Largest impedance the supply network presents to the bridge, 100 Hz to 10 MHz."""
    best = (0.0, 0.0)
    for k in range(0, 1001):
        f = 100 * 10 ** (k / 200)
        z = split(f, r_src, l_f, r_f)[1]
        if z > best[0]:
            best = (z, f)
    return best


if __name__ == "__main__":
    print(f"harness: {R_HARNESS * 1e3:.0f} mOhm, {L_HARNESS * 1e6:.2f} uH (assumed 0.30 m)")
    for src, r_src in SOURCES.items():
        print(f"\nSource: {src}")
        for name, (l_f, r_f) in FILTERS.items():
            s40, z40 = split(40e3, r_src, l_f, r_f)
            s80, z80 = split(80e3, r_src, l_f, r_f)
            v_pk, i_pk = step(r_src, l_f, r_f)
            z_pk, f_pk = z_out_peak(r_src, l_f, r_f)
            print(f"  {name}")
            print(f"    share of ripple current in harness: {s40 * 100:.0f} % at 40 kHz, {s80 * 100:.0f} % at 80 kHz")
            for i_pk_phase in CURRENTS:
                i_ac = i_pk_phase / 2
                print(
                    f"    I_pk {i_pk_phase:.2f} A: harness <= {i_ac * s40 * 1e3:.0f} / {i_ac * s80 * 1e3:.0f} mA rms,"
                    f" VM ripple <= {i_ac * z40 * 1e3:.0f} / {i_ac * z80 * 1e3:.0f} mV rms (40 / 80 kHz)"
                )
            print(f"    hard switch-on from 0 V: VM peak {v_pk:.2f} V, inrush peak {i_pk:.1f} A")
            print(f"    largest source impedance at the bridge: {z_pk:.2f} Ohm at {f_pk / 1e3:.1f} kHz")
            print(f"    DC drop at 0.39 A / 1.2 A stall: {(r_f) * 0.39 * 1e3:.0f} / {(r_f) * 1.2 * 1e3:.0f} mV in the added part")
    p_max = 6.0 * 0.39
    print(f"\nConstant-power input resistance magnitude at 6.0 V, {p_max:.1f} W: {6.0 ** 2 / p_max:.0f} Ohm")
