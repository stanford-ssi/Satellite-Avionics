# Finertia

Finertia is the reaction wheel controller for the Bleps spacecraft. It is a 26 × 26 mm board that bolts to the shaft face of a Faulhaber 2610T006B brushless motor and drives it with field-oriented control. The motor’s own rotor is the wheel. The name joins the Anableps fish’s fin to the rotor’s inertia.

<p>
  <img src="review/Finertia-Mk1.2-shaft-face.png" width="45%" alt="Mk 1.2 component side, which faces the shaft">
  <img src="review/Finertia-Mk1.2-motor-face.png" width="45%" alt="Mk 1.2 motor side">
</p>

## Status

Mk 1.2 is the revision in this tree: a schematic and a board routed on 5 December 2026. KiCad 10 reports no electrical, design-rule or schematic-parity violation and no warning. Its fabrication files were plotted on 11 December 2026. It has not been ordered and has no firmware yet.

Mk 1.1 has fabrication files and firmware and can be built as a bench article. Its board is `Rotor.kicad_pcb` at commit `fc06ac3`.

- No board of either revision has been built, so every number here is a calculation or a data-sheet value.
- Neither is a flight design. Nothing has been tested for radiation, vacuum, temperature or vibration.
- The firmware is a bench image for Mk 1.1. It coasts on any reset or after 250 ms without a command, cannot take over a spinning rotor, and keeps its calibration in RAM. It must not be loaded onto a Mk 1.2 board, whose pins are assigned differently.

## Design summary

| | Mk 1.1 | Mk 1.2 |
| --- | --- | --- |
| Motor | Faulhaber 2610T006B, 6 V winding, three digital Hall sensors | the same |
| Speed and momentum | up to 4000 rpm, 0.331 mN·m·s | the same |
| Supply | switched 2S battery (6.0 to 8.4 V) for the bridge, 3.3 V for logic from the harness | switched 2S battery only; a TPS54226 on the board makes 3.3 V |
| Controller | RP2350A, booting from a 512 KiB MRAM | the same |
| Bridge | DRV8311P-Q1, which makes the PWM and is set over SPI | DRV8311H, with PWM from the RP2350 |
| Current sensing | two INA241A3 amplifiers on 0.100 Ω shunts, ±290 mA | the same |
| Vehicle link | classical CAN through a TCAN330G | the same |
| Supervision | external watchdog, board temperature sensor | the watchdog power-cycles the 3.3 V regulator; board temperature sensor |
| Board | six layers, 1.6 mm, 70 parts, all on the shaft face | six layers, 1.6 mm, 123 parts on both faces |

## Connectors

J2 is the vehicle harness, a 6-way Harwin Gecko-SL. Its contact order differs in every revision, Mk 1.0 included, so a harness made for one must not be used on another.

| Contact | Mk 1.1 | Mk 1.2 |
| --- | --- | --- |
| 1 | VBATT, switched 2S | CAN_H |
| 2 | GND | GND |
| 3 | CAN_H | VBATT, switched 2S |
| 4 | GND | CAN_L |
| 5 | 3.3 V | not connected |
| 6 | CAN_L | GND |

J3 is the motor ribbon, the same in both revisions.

| Contact | Signal |
| --- | --- |
| 1, 2, 3 | Phase C, phase B, phase A |
| 4 | GND |
| 5 | Hall supply, 3.3 V |
| 6, 7, 8 | Hall C, Hall B, Hall A |

The ribbon’s wire order was read from Faulhaber’s drawing and has not been checked on a motor. See [Mechanical and harness interface](DESIGN.md#mechanical-and-harness-interface).

## Supply requirements

The board has nothing in series with its supply: no fuse, current limit, soft start or reverse-polarity protection. The vehicle has to provide those.

- VBATT must come from a 2S pack and stay below 12 V at J2. Its switch must conduct in both directions while on, because braking returns energy to the bus.
- Mk 1.1 also needs 3.3 V at J2, held at 3.2 to 3.6 V and current-limited for this node. Mk 1.2 makes its own.

The reasoning is in [Spacecraft bus interface](DESIGN.md#spacecraft-bus-interface). The load a Mk 1.2 board puts on its switch is in [Load switch for a Mk 1.2 board](DESIGN.md#load-switch-for-a-mk-12-board).

## Building it

Both revisions order as six layers, 1.6 mm, JLCPCB stackup JLC06161H-2116A, ENIG, with epoxy-filled and capped vias. Parts are listed by manufacturer part number.

| | Mk 1.1 | Mk 1.2 |
|---|---|---|
| Bare board | [Gerbers and drill](fabrication/Finertia-Mk1.1-Gerbers-and-drill.zip) | [Gerbers and drill](fabrication/Finertia-Mk1.2-Gerbers-and-drill.zip) |
| Parts | [Bill of materials](fabrication/Finertia-Mk1.1-BOM.csv) | [Bill of materials](fabrication/Finertia-Mk1.2-BOM.csv) |
| Placement | [Export command](DESIGN.md#pcb-construction-and-assembly) | [Shaft face](fabrication/Finertia-Mk1.2-placement-shaft-face.pos), [motor face](fabrication/Finertia-Mk1.2-placement-motor-face.pos), [assembly drawing](fabrication/Finertia-Mk1.2-assembly.pdf) |
| Paste stencil | Shaft face | Both faces |

Mk 1.2 has not been ordered. What its files do and do not settle is in [Release state](DESIGN.md#release-state).

Stake J2 to the board with epoxy before its first mating. Its solder joints are the only thing holding it. See [J2 retention](DESIGN.md#mechanical-and-harness-interface).

Then follow [Build and program](firmware/PROGRAMMING.md) and the [bench bring-up plan](DESIGN.md#bench-bring-up). The control scheme and CAN commands are in [Motor control and CAN](firmware/CONTROL.md).

## Checks

- `checks/run.sh` runs KiCad’s ERC, DRC and parity checks and nine further checks on the board. See [checks/README.md](checks/README.md).
- `firmware/tests/run.sh` runs the firmware on a desktop against a simulated board and motor, over 41 scenarios. See [firmware/tests/README.md](firmware/tests/README.md).
- The Python scripts in `review/` reproduce calculations quoted in the design record.

## Files

| Path | Contents |
| --- | --- |
| [Rotor.kicad_pro](Rotor.kicad_pro) | KiCad 10 project: the Mk 1.2 schematic, five sheets, and the routed board |
| Schematic PDF: [Mk 1.2](review/Finertia-Mk1.2-schematic.pdf), [Mk 1.1](review/Reaction-Wheel-Controller-schematic.pdf) | For reading without KiCad |
| [Block diagram](Block%20Diagram.png) | Mk 1.2, with its [Draw.io source](Block%20Diagram.drawio) |
| [DESIGN.md](DESIGN.md) | The design record: revision notes, interface analysis, layout decisions, calculations and sources |
| `checks/` | Scripts that check the schematic and board for defects KiCad does not report |
| `fabrication/` | Gerber archives, bills of materials, the Mk 1.2 placement lists, assembly drawing and pick-and-place holder, and the scripts that make them |
| `firmware/` | Bench firmware, its host tests, the MRAM programmer and their guides |
| `review/` | Renders, figures, check reports and calculation scripts |
| `artwork/` | The rear legend artwork and the script that applies it |
| `models/` | 3D models of the motor, spacers and custom packages |

## Open items

- Firmware for Mk 1.2, then braking and reversal with calibration stored in the MRAM.
- Check the motor ribbon’s wire order on a motor before ordering Mk 1.2.
- Before a Mk 1.2 order: settle the points under [Mk 1.2 routing](DESIGN.md#mk-12-routing), and confirm filled and capped vias and the price of the 0.20 mm vias with the fabricator.
- On Mk 1.1 the driver generates PWM in 250 steps at 40 kHz. Compare that against 20 kHz with dither on the bench.
- Choose the current-sense filter capacitors, C30 and C31, on the bench. The fitted 22 pF does not filter.
- Measure the motor’s magnetic field at the MRAM. On Mk 1.2 the MRAM is on the motor face, 1.6 mm from the motor’s mounting face.
- Write a thermal budget and run a vacuum soak.
- Spacecraft bus. The architecture record names CAN FD and this firmware speaks classical CAN. Decide whether the wheels share that bus, and test a wheel on a bus carrying FD frames before sharing it.
- Latch-up on 3.3 V. On Mk 1.2 the watchdog power-cycles the regulator and nothing limits the rail current. A latch-off limiter after the regulator (TPS2553-1 is the candidate) is left for a later revision.
