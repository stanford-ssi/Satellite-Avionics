# Finertia

Finertia is the reaction wheel controller for the Bleps spacecraft. It is a 26 × 26 mm board that bolts to the shaft face of a Faulhaber 2610T006B brushless motor and drives it with field-oriented control. The motor’s own rotor is the wheel. The name joins the Anableps fish’s fin to the rotor’s inertia.

<p>
  <img src="review/Finertia-Mk1.1-shaft-face.png" width="45%" alt="Component side, which faces the shaft">
  <img src="review/Finertia-Mk1.1-motor-face.png" width="45%" alt="Motor side, with the rear artwork">
</p>

## Status

Mk 1.1 is ready to build as a bench article. It is not a flight design.

- The schematic and layout pass KiCad 10’s electrical, design-rule and schematic-parity checks.
- No board has been built, so every number here is a calculation or a data-sheet value.
- The firmware is a bench image. It coasts on any reset or after 250 ms without a command, cannot take over a spinning rotor, and keeps its calibration in RAM.
- Nothing has been tested for radiation, vacuum, temperature or vibration.

## Design summary

| | Mk 1.1 |
| --- | --- |
| Motor | Faulhaber 2610T006B, 6 V winding, three digital Hall sensors |
| Speed and momentum | up to 3000 rpm, 0.248 mN·m·s |
| Supply | switched 2S battery (6.0 to 8.4 V) for the bridge, regulated 3.3 V for logic |
| Controller | RP2350A, booting from a 512 KiB MRAM |
| Bridge | DRV8311P-Q1 with integrated FETs |
| Current sensing | two INA241A3 amplifiers on 0.100 Ω shunts in phases A and B, ±290 mA |
| Vehicle link | classical CAN through a TCAN330G |
| Supervision | reset supervisor, external watchdog, board temperature sensor |
| Board | six layers, 1.6 mm, all 70 parts on the shaft-facing side |

## Connectors

J2 is the vehicle harness, a 6-way Harwin Gecko-SL.

| Contact | Signal |
| --- | --- |
| 1 | VBATT, switched 2S |
| 2 | GND |
| 3 | CAN_H |
| 4 | GND |
| 5 | 3.3 V |
| 6 | CAN_L |

J3 is the motor ribbon.

| Contact | Signal |
| --- | --- |
| 1, 2, 3 | Phase C, phase B, phase A |
| 4 | GND |
| 5 | Hall supply, 3.3 V |
| 6, 7, 8 | Hall C, Hall B, Hall A |

Mk 1.0 had J2 contacts 4 and 5 the other way round. A Mk 1.0 harness must not be used on this board.

## Supply requirements

The board has nothing in series with either supply: no fuse, current limit, soft start or reverse-polarity protection. The vehicle has to provide those.

- VBATT must come from a 2S pack and stay below 12 V at J2. Its switch must conduct in both directions while on, because braking returns energy to the bus.
- The 3.3 V rail must hold 3.2 to 3.6 V at J2 and should be current-limited for this node.

The reasoning is in [Spacecraft bus interface](DESIGN.md#spacecraft-bus-interface).

## Building it

Order bare boards from [the Mk 1.1 Gerber archive](fabrication/Finertia-Mk1.1-Gerbers-and-drill.zip): six layers, 1.6 mm, JLCPCB stackup JLC06161H-2116A, ENIG, epoxy-filled and capped vias. No bottom stencil is needed.

Order parts from [the bill of materials](fabrication/Finertia-Mk1.1-BOM.csv), which lists the fitted parts by manufacturer part number.

Stake J2 to the board with epoxy before its first mating. Its solder joints are the only thing holding it. See [J2 retention](DESIGN.md#mechanical-and-harness-interface).

Then follow [Build and program](firmware/PROGRAMMING.md) and the [bench bring-up plan](DESIGN.md#bench-bring-up). The control scheme and CAN commands are in [Motor control and CAN](firmware/CONTROL.md).

## Files

| Path | Contents |
| --- | --- |
| [Rotor.kicad_pro](Rotor.kicad_pro) | KiCad 10 project. Four sheets: harness, CAN and housekeeping, motor control, three-phase bridge |
| [Schematic PDF](review/Reaction-Wheel-Controller-schematic.pdf) | The same four sheets, for reading without KiCad |
| [DESIGN.md](DESIGN.md) | The design record: revision notes, interface analysis, layout decisions, calculations and sources |
| `fabrication/` | Gerber archives and the bill of materials |
| `firmware/` | Bench firmware, the MRAM programmer and their guides |
| `review/` | Renders, routing figures and check reports |
| `artwork/` | The rear legend artwork and the script that applies it |

## Open items

- Braking and reversal in firmware, with calibration stored in the MRAM.
- The driver generates PWM in 250 steps at 40 kHz. Compare that against 20 kHz with dither on the bench.
- Choose the current-sense filter capacitors, C30 and C31, on the bench. The fitted 22 pF does not filter.
- Measure the magnetic field at the MRAM with the motor fitted.
- Write a thermal budget and run a vacuum soak.
- Add bolt-down fixings for J2 in the next revision.
