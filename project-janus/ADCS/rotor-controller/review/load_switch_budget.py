#!/usr/bin/env python3
"""Bus power and current of one Finertia Mk 1.2 board, for sizing its EPS load switch.

Run:  python3 review/load_switch_budget.py

Everything here is calculated from data sheets and the motor catalog.  Nothing is measured.
The results are quoted in DESIGN.md, "Load switch for a Mk 1.2 board".
"""
import math

# Bus -------------------------------------------------------------------------------------
V_HI, V_LO = 8.4, 6.0            # V, 2S bus limits

# Motor: Faulhaber 2610T006B, data sheet edition 2026 Jul. 28, values at 22 degC ------------
R_LL = 6.97                      # ohm, phase to phase
R_PH = R_LL / 2                  # ohm, per phase in the sinusoidal model
K_E = 0.922e-3                   # V/rpm, catalog back-EMF constant (block commutation)
K_Q = 8.0e-3                     # N*m per ampere of phase-peak current (DESIGN.md, "Speed envelope")
K_M = 8.8e-3                     # N*m/A, catalog torque constant (DC-equivalent)
C_0, C_V = 0.035e-3, 8.85e-9     # N*m and N*m/rpm, catalog friction terms
RPM = 5000.0                     # speed ceiling under consideration (firmware limit is 4000)
DUTY_RANGE = 0.725               # usable line-to-line fraction of the bus in the present firmware

# Logic on +3V3, mA.  (typical low, typical high, bound) ------------------------------------
LOGIC = {
    # RP2350 data sheet build 2025-07-29, Table 1446: 38.7 to 52.7 mW at 3.3 V, typical only
    'RP2350':            (12.0, 16.0, 16.0),
    # INA241x-Q1 SBOSA31D 6.5: 2.5 mA typ, 3.2 mA max over temperature, two parts
    'INA241A3 x2':       (5.0, 5.0, 6.4),
    # Faulhaber AN 163 (20.07.2026) Table 4: 6 mA typ, 12 mA max
    'Hall sensors':      (6.0, 6.0, 12.0),
    # R11 to R13, 3.3 k each: 1 mA while an output is low, half the time on average
    'Hall pull-ups':     (1.5, 1.5, 3.0),
    # TCAN33x SLLSEQ7F 5.5: recessive 3.5 mA max, dominant into 60 ohm 55 mA max
    'TCAN330G':          (0.0, 3.5, 55.0),
    # MR25H40 Revision 12.6 Table 9: standby 0.09 mA, read at 40 MHz 12 mA typ, write 42 mA max
    'MR25H40':           (0.09, 12.0, 42.0),
    # LED 0.3 mA, TMP100 0.07 mA
    'LED and U5':        (0.4, 0.4, 0.4),
}
ETA = 0.80                       # assumed efficiency of U10 (TPS54226) at these loads; not from a curve

# Bridge supply, DRV8311 SLVSFN2B 7.5 (specified at VM = 12 V), A ----------------------------
IVM_RUN_TYP, IVM_RUN_MAX = 0.010, 0.015      # switching at 25 kHz
IVM_IDLE_TYP, IVM_IDLE_MAX = 0.007, 0.012    # awake, not switching
# asleep: 1.5 uA typ, 9 uA max, taken as zero

# Capacitance, nominal, from the schematic --------------------------------------------------
C_VBATT = 22e-6 + 3 * 10e-6 + 1e-6 + 4 * 0.1e-6      # C24, C40 C41 C53, C49, four 100 nF
C_VBATT_AT_8V4 = 41e-6                               # DESIGN.md, capacitors at their operating points
C_3V3 = 2 * 22e-6 + 4.7e-6 + 16 * 0.1e-6             # C46 C47, C5, sixteen 100 nF
T_SS = (0.87e-3, 1.26e-3)                            # s, U10 soft start, minimum and typical


def motor(i_pk):
    """Electrical input (W) and line-to-line peak voltage (V) at RPM with phase-peak current i_pk."""
    w = RPM * 2 * math.pi / 60
    e_ll = math.sqrt(3) * (2 / 3) * K_Q * w
    p = K_Q * i_pk * w + 3 * (i_pk / math.sqrt(2)) ** 2 * R_PH
    return p, e_ll + math.sqrt(3) * R_PH * i_pk


def logic_at_bus():
    lo = sum(v[0] for v in LOGIC.values())
    hi = sum(v[1] for v in LOGIC.values())
    mx = sum(v[2] for v in LOGIC.values())
    return [x * 1e-3 * 3.3 / ETA for x in (lo, hi, mx)], (lo, hi, mx)


def row(name, logic_lo, logic_hi, ivm_lo, ivm_hi, p_motor, v_lo=V_LO):
    """Power range, and current from the least power at V_HI to the most power at v_lo."""
    p = [logic + ivm * v + p_motor for logic, ivm in ((logic_lo, ivm_lo), (logic_hi, ivm_hi)) for v in (V_HI, v_lo)]
    i_min = (logic_lo + ivm_lo * V_HI + p_motor) / V_HI
    i_max = (logic_hi + ivm_hi * v_lo + p_motor) / v_lo
    print(f'{name:44s} {min(p):5.2f} to {max(p):5.2f} W   {i_min * 1e3:4.0f} to {i_max * 1e3:4.0f} mA')
    return min(p), max(p), i_min, i_max


def main():
    (l_lo, l_hi, l_max), ma = logic_at_bus()
    print(f'Logic at 3.3 V: {ma[0]:.0f} to {ma[1]:.0f} mA typical, {ma[2]:.0f} mA bound')
    print(f'Logic at the bus: {l_lo:.2f} to {l_hi:.2f} W typical, {l_max:.2f} W bound\n')

    i_hold = (C_0 + C_V * RPM) / K_Q
    print(f'Motor at {RPM:.0f} rpm')
    for label, i in (('hold', i_hold), ('firmware limit', 0.100), ('sense range', 0.29)):
        p, v = motor(i)
        print(f'  {label:15s} {i * 1e3:5.1f} mA peak: {p:.3f} W, {v:.2f} V line to line, '
              f'bus {v / DUTY_RANGE:.2f} V at the present duty range')

    print('\nOne board')
    rows = {}
    row('stopped, bridge asleep', l_lo, l_hi, 0, 0, 0)
    row('stopped, bridge awake', l_lo, l_hi, IVM_IDLE_TYP, IVM_IDLE_MAX, 0)
    v_hold = motor(i_hold)[1] / DUTY_RANGE
    rows['hold'] = row(f'holding {RPM:.0f} rpm (bus above {v_hold:.2f} V)', l_lo, l_hi, IVM_RUN_TYP, IVM_RUN_TYP,
                       motor(i_hold)[0], v_lo=v_hold)
    rows['acc'] = row('accelerating at 0.100 A, typical', l_lo, l_hi, IVM_RUN_TYP, IVM_RUN_TYP, motor(0.100)[0])
    rows['acc_bound'] = row('accelerating at 0.100 A, bounds', l_max, l_max, IVM_RUN_MAX, IVM_RUN_MAX, motor(0.100)[0])
    rows['raised'] = row('accelerating at 0.29 A, bounds', l_max, l_max, IVM_RUN_MAX, IVM_RUN_MAX, motor(0.29)[0])
    print(f'{"winding across the bus (stall)":44s} {V_LO ** 2 / R_LL:5.1f} to {V_HI ** 2 / R_LL:5.1f} W   '
          f'{V_LO / R_LL:4.2f} to {V_HI / R_LL:4.2f} A')

    print('\nThree boards on one switch')
    for k, a in rows.items():
        print(f'  {k:10s} {3 * a[0]:.2f} to {3 * a[1]:.2f} W   {3 * a[2]:.2f} to {3 * a[3]:.2f} A')
    print(f'  capacitance {3 * C_VBATT * 1e6:.0f} uF nominal')

    print('\nBraking (DC-equivalent model, returned power E*I - R*I^2)')
    e = K_E * RPM
    for i_pk in (0.100, 0.29):
        i_dc = i_pk * K_Q / K_M
        gross = e * i_dc - R_LL * i_dc ** 2
        net_hi = gross - l_lo - IVM_RUN_TYP * V_HI
        net_lo = gross - l_hi - IVM_RUN_TYP * V_LO
        print(f'  {i_pk:.3f} A peak: gross {gross:.2f} W; after the board\'s own draw '
              f'{net_hi / V_HI * 1e3:.0f} mA at {V_HI} V, {net_lo / V_LO * 1e3:.0f} mA at {V_LO} V')
    print(f'  maximum {e ** 2 / (4 * R_LL):.2f} W at {e / (2 * R_LL) * K_M / K_Q:.2f} A peak')

    print('\nTurn-on')
    for c in (C_VBATT, C_VBATT_AT_8V4):
        print(f'  {c * 1e6:.0f} uF to {V_HI} V at 0.5 A: {c * V_HI / 0.5 * 1e3:.2f} ms')
    for t in T_SS:
        i_rail = C_3V3 * 3.3 / t + ma[1] * 1e-3
        print(f'  3.3 V soft start {t * 1e3:.2f} ms: {i_rail * 1e3:.0f} mA on the rail, '
              f'{i_rail * 3.3 / ETA / V_LO * 1e3:.0f} mA from a {V_LO} V bus')

    print('\nADM1176 (Rev. C: limit 97 to 103 mV, fault timer from 90 mV, fast trip 115 mV, ADC 105.84 mV)')
    for rs in (0.02, 0.075, 0.125, 0.2, 0.4):
        print(f'  {rs * 1e3:5.0f} mohm: timer from {0.090 / rs:.2f} A, limit {0.097 / rs:.2f} to {0.103 / rs:.2f} A, '
              f'ADC full scale {0.10584 / rs:.2f} A')

    print('\nA fault current on the 3.3 V rail seen at the bus')
    print(f'  0.45 A at the bus is {0.45 * V_LO * ETA / 3.3:.2f} to {0.45 * V_HI * 0.9 / 3.3:.2f} A on the rail')
    print(f'  100 mA on the rail adds {0.1 * 3.3 / ETA / V_HI * 1e3:.0f} to {0.1 * 3.3 / ETA / V_LO * 1e3:.0f} mA at the bus')


main()
