#!/usr/bin/env python3
"""Finertia Mk 1.2: regulator capacitors and inductor at their operating points.

Reproduces the figures in DESIGN.md, "Regulator capacitors and inductor at
their operating points". Run with: python3 review/regulator_parts.py

Inputs, all read on 2026-12-04. The capacitance curves are the makers'
typical curves, published for reference, not guaranteed limits.

TDK C2012X7S1E106K125AE (C40, C41, C53), 10 uF +/-10 %, 25 V, X7S.
  Product page, characteristic graphs: capacitance against DC bias at 25 C,
  and against temperature with 12.5 V applied.
Murata GRM31CC71E226ME15 (C46, C47), 22 uF +/-20 %, 25 V, X7S.
  pim.murata.com characteristic data: change against DC bias (25 C,
  0.5 V rms), against temperature (no bias) and against AC level (no bias,
  25 C, relative to 0.5 V rms).
KEMET T521B226M025ATE100 (C24), 22 uF +/-20 %, 25 V. KEMET specification
  sheet generated 2026-12-04. No curve of capacitance against bias; taken as
  constant because tantalum pentoxide is not ferroelectric (assumption).
Coilcraft XAL4030-332ME (L2), Document 806 revised 02/25/26.
TI TPS54226, SLVSA14E: Table 1, Eq. 5 to 8, Auto-Skip Eco-Mode Control,
  electrical characteristics (current limit, not production tested).
"""
import math

# (DC bias in V, capacitance in uF)
TDK_10UF = [(0, 10.00), (4, 8.588), (6.3, 7.069), (10, 4.949),
            (12.5, 3.864), (16, 2.857), (25, 1.577)]
TDK_TEMP_AT_12V5 = {-55: 3.799 / 3.864, 85: 3.545 / 3.864, 125: 3.495 / 3.864}

MURATA_BIAS_3V3 = 1 - 0.0978        # change at 3.3 V DC
MURATA_TEMP_M40 = 1 - 0.149         # -40 C, no bias
MURATA_TEMP_85 = 1 - 0.057          # 85 C, no bias
MURATA_AC_10MV = 1 - 0.228          # 10 mV rms against 0.5 V rms, no bias
MURATA_TOL_LOW = 0.8

C24_UF = 22.0
SMALL_VBATT_UF = 1.3                # C49 1 uF, C25, C26, C42 100 nF, nominal

L2_H = 3.3e-6
L2_TOL = 0.2
L2_ISAT_A = 5.9                     # 30 % inductance drop, typical, 25 C
L2_IRMS_A = 5.0                     # 20 C rise
F_SW = 700e3
V_OUT = 3.31
I_LIMIT_A = (2.5, 3.1, 4.5)         # valley, min / typ / max
V_BUS = (6.0, 8.4)
I_LOAD_A = (0.031, 0.042)           # estimated logic load


def tdk(v):
    for (v0, c0), (v1, c1) in zip(TDK_10UF, TDK_10UF[1:]):
        if v0 <= v <= v1:
            return c0 + (c1 - c0) * (v - v0) / (v1 - v0)
    raise ValueError(v)


def vbatt_total(v):
    return C24_UF + 3 * tdk(v) + SMALL_VBATT_UF


def energy_j(v0, v1, steps=20000):
    """Integral of C(V) V dV, midpoint rule."""
    dv = (v1 - v0) / steps
    return sum(vbatt_total(v0 + (i + 0.5) * dv) * 1e-6 * (v0 + (i + 0.5) * dv) * dv
               for i in range(steps))


def f_pole(l_h, c_f):
    return 1 / (2 * math.pi * math.sqrt(l_h * c_f))


print("Input ceramics, each (uF):")
for v in (6.0, 8.4, 13.0, 15.0):
    print(f"  {v:4.1f} V  {tdk(v):.2f}   pair {2 * tdk(v):.1f}")
low = 2 * tdk(8.4) * 0.9 * TDK_TEMP_AT_12V5[85]
print(f"  pair at 8.4 V, both 10 % low, 85 C: {low:.1f} uF")

print("\nCapacitance on VBATT (uF) and braking energy:")
for v in (6.0, 8.4, 13.0, 15.0):
    print(f"  {v:4.1f} V  {vbatt_total(v):.1f}")
for v1 in (13.0, 15.0):
    e = energy_j(8.4, v1)
    nominal = 0.5 * 53e-6 * (v1 ** 2 - 8.4 ** 2)
    print(f"  8.4 V to {v1:.0f} V: {e * 1e3:.2f} mJ ({nominal * 1e3:.2f} mJ at 53 uF nominal); "
          f"{e / 0.49 * 1e3:.1f} ms at 0.49 W")

pair = 2 * 22 * MURATA_BIAS_3V3
corner = pair * MURATA_TOL_LOW * MURATA_TEMP_M40 * MURATA_AC_10MV
print("\nOutput pair C46 + C47 (uF):")
print(f"  3.3 V bias, 25 C, 0.5 V rms: {pair:.1f}")
print(f"  and a 10 mV rms signal:      {pair * MURATA_AC_10MV:.1f}")
print(f"  and 20 % low, -40 C:         {corner:.1f}")
print("LC double pole, SLVSA14E Eq. 5 (kHz):")
for label, l_h, c_uf in (("3.3 uH, 39.7 uF", L2_H, pair),
                         ("3.3 uH, corner", L2_H, corner),
                         ("2.64 uH, corner", L2_H * (1 - L2_TOL), corner),
                         ("Table 1, 22 uF", L2_H, 22.0),
                         ("Table 1, 68 uF", L2_H, 68.0)):
    print(f"  {label:18s} {f_pole(l_h, c_uf * 1e-6) / 1e3:.1f}")

print("\nInductor ripple, SLVSA14E Eq. 6, and peak current:")
for v_in in V_BUS:
    for l_h in (L2_H, L2_H * (1 - L2_TOL)):
        ipp = V_OUT / v_in * (v_in - V_OUT) / (l_h * F_SW)
        print(f"  {v_in} V, {l_h * 1e6:.2f} uH: {ipp:.2f} A p-p; "
              f"peak {2 + ipp / 2:.2f} A at 2 A load; "
              f"{I_LIMIT_A[2] + ipp:.2f} A at the {I_LIMIT_A[2]} A valley limit "
              f"(Isat {L2_ISAT_A} A typical)")

print("\nLight-load pulse (on-time as in continuous conduction, one pulse per burst):")
for v_in in V_BUS:
    t_on = V_OUT / (v_in * F_SW)
    i_pk = (v_in - V_OUT) * t_on / L2_H
    t_off = i_pk * L2_H / V_OUT
    q = 0.5 * i_pk * (t_on + t_off)
    print(f"  {v_in} V: on {t_on * 1e9:.0f} ns, peak {i_pk:.2f} A, charge {q * 1e6:.2f} uC; "
          f"step {q / (pair * 1e-6) * 1e3:.0f} mV on {pair:.1f} uF, "
          f"{q / (corner * 1e-6) * 1e3:.0f} mV on {corner:.1f} uF; "
          f"rate {I_LOAD_A[0] / q / 1e3:.0f} to {I_LOAD_A[1] / q / 1e3:.0f} kHz")

# Output ring if the low-side switch is held on with the output charged.
# SLVSA14E, Over/Under Voltage Protection: above 120 % of target the high-side
# driver turns off "and the low-side MOSFET turns on". The Output Discharge
# Control section says the low-side switch is not used for discharge. The two
# passages disagree; this is the case in which the first one holds.
# Series RLC from V0 with R = low-side switch 110 mOhm (typical, 25 C) + L2 DCR.
# L2 saturation above 5.9 A is ignored, so the true peak current is higher.
print("\nOutput ring after an overvoltage trip that holds the low-side switch on:")
V0 = 1.2 * V_OUT
R_LOOP = 0.110 + 0.026
RAIL_OTHER_UF = 3.5                 # 21 x 100 nF and C5 (about 1.5 uF at 3.3 V)
for label, c_uf in (("typical", pair + RAIL_OTHER_UF), ("low corner", corner + RAIL_OTHER_UF)):
    c = c_uf * 1e-6
    w0 = 1 / math.sqrt(L2_H * c)
    z0 = math.sqrt(L2_H / c)
    zeta = R_LOOP / (2 * z0)
    wd = w0 * math.sqrt(1 - zeta ** 2)
    phi = math.atan2(math.sqrt(1 - zeta ** 2), zeta)
    i_pk = V0 / z0 * math.exp(-zeta * w0 * phi / wd)
    v_min = -V0 * math.exp(-math.pi * zeta / math.sqrt(1 - zeta ** 2))
    print(f"  {label}: C {c_uf:.1f} uF, V0 {V0:.2f} V, Z0 {z0 * 1e3:.0f} mOhm, zeta {zeta:.2f}; "
          f"peak {i_pk:.1f} A after {phi / wd * 1e6:.0f} us; first negative peak {v_min:.2f} V "
          f"after {math.pi / wd * 1e6:.0f} us; stored energy {0.5 * c * V0 ** 2 * 1e3:.2f} mJ")
