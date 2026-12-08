# Board checks

These scripts look for defects that KiCad's ERC and DRC do not report. Each check
exists because the defect it finds either reached a review of this board or would
have been found only by hand.

## Running

```sh
checks/run.sh              # all checks, about 6 s
checks/run.sh --schematic  # the checks that need no layout
checks/selftest.sh         # confirm that every check still fires
```

`run.sh` needs KiCad installed (tested with 10.0.0 on macOS). Set `KICAD_PYTHON`
and `KICAD_CLI` if KiCad is somewhere else. The scripts copy the project to a
temporary directory and work on the copy, so they are safe to run while KiCad has
the project open and they never write to it.

Options: `--only weak_joins,keepouts` runs a subset, `--board other.kicad_pcb`
checks a different board file, `--json out.json` also writes the findings to a file.

`--schematic` is for a schematic that has changed before the board has been
updated from it, as Mk 1.2 was until it was laid out. It runs
ERC, `cap_voltage`, `team_parts` and `doc_numbers`, reading the parts and nets
from KiCad's netlist export (`schparts.py`) because the board still holds the
previous revision's parts. The plain run fails on schematic parity in that state,
as it should.

The exit status is 0 when every required check passes and 1 otherwise.

## What each check does

| Check | Finds | Limit and where it comes from |
|---|---|---|
| `kicad` | ERC and DRC violations, unconnected items, differences between schematic and board | KiCad's own rules in the project files |
| `weak_joins` | Two pieces of copper on one net whose only connection is an overlap smaller than 0.004 mm² | The Mk 1.0 board had a via touching a pad by 0.0002 mm²; KiCad counted it as connected. A 0.13 mm track ending on a pad overlaps it by about 0.017 mm² |
| `keepouts` | Vias, tracks, pads or pours inside a rule area that forbids them | The rule areas drawn on the board. KiCad's DRC missed vias in these areas on Mk 1.0 |
| `return_vias` | Signal vias that move a signal between layers referenced to different ground planes, with the distance to the nearest ground via | Team practice set on 2026-11-27. The 1.0 mm threshold is the one used in the Mk 1.1 review; it is not derived from a rise time |
| `track_loops` | Tracks of one net that close a loop: copper that could be removed without disconnecting anything, such as a second track from a pad back to the trunk it already sits on. Zone fills are left out | River's routing rule of 2026-12-04, after Mk 1.1, which has 14 such loops on `+3V3` and ground. A loop that is meant is waived by net and position with a reason |
| `path_width` | The narrowest point on the widest copper route from the supply connector to the bridge. The end pads are terminals: the route starts at the copper a pad overlaps or at a via placed in the pad, so a contact land narrower than the limit is not counted | A regression guard set just under the routed value (0.51 mm on Mk 1.2; Mk 1.1 measures 0.90 mm). It is not an ampacity limit, and it does not count vias. `review/supply_path.py` calculates the resistance of the same path |
| `cap_voltage` | Capacitors whose peak voltage exceeds 60 % of their rating | CL-000001, the team capacitor standard. Peak voltages per net are listed in `config.json` |
| `heights` | Parts on the motor face taller than the gap to the motor flange allows | 2.5 mm gap from `DESIGN.md`, less an assumed 0.5 mm clearance |
| `team_parts` | Resistors, capacitors and inductors whose part numbers are not in the team lists | `component_library/kicad-libraries/SSI_Passives/csv`, the part numbers in the `SSI_Passives_v2` symbol library, and the capacitor standard. Exceptions are listed by reference with a reason |
| `doc_numbers` | Figures in the documents that no longer follow from the speed limit in the firmware | Motor constants from the Faulhaber 2610T006B data sheet and `DRIVE_MAX_RPM` in `firmware/src/drive.h` |

All limits, net names, reference designators and waivers are in `config.json`,
each with a `basis` entry saying where the number came from.

## Reading the output

Each check prints `pass`, `advisory` or `FAIL`. Lines starting with `!!` are
findings. Other lines are measurements, printed so that a reviewer can see what
was measured and not only that it passed.

A check listed under `advisory` in `config.json` reports findings without failing
the run. None is advisory now. `team_parts` was advisory for Mk 1.1, whose bill
of materials predates the team lists.

`return_vias` fails only for the nets matched by `fast_nets` (clocks, the data
that moves with them, PWM, logic-level CAN). Other nets are listed with their
distances. A via can be waived by net and position with a written reason; waived
vias are still printed.

When reviewing a board, read three things besides the pass marks: the waiver
list, the `basis` entries for any limit that changed, and the result of
`selftest.sh`.

## Self-test

`selftest.sh` puts one defect per check into a temporary copy (a track stub that
clips a pad by 4 µm, a via in a keep-out, a clock via with its ground vias
removed, a capacitor relabelled 16 V, and so on) and requires each check to
report it. Run it after changing `rules.py`, `kboard.py` or KiCad itself. A check
that passes on a clean board and has never been shown a defect proves nothing.

## What these checks do not cover

- They do not analyse signal integrity, current density, temperature or
  creepage. `path_width` and `return_vias` report geometry only.
- `cap_voltage` and `heights` are only as good as the voltage and height tables
  in `config.json`. A new net or a new footprint on the motor face with no entry
  is reported as an error so that the table gets updated.
- `doc_numbers` checks the claims listed in `config.json`. A number added to a
  document is not checked until a claim is added for it.
- A sliver between a pad and a via cannot be seeded in the self-test, because
  KiCad assigns a new via the net of the plane it passes through when a board is
  saved or loaded. The self-test uses a track stub, which goes through the same
  code.

## Updating for a new board revision

In `config.json`: the `path_width` end points (the bridge reference designator
and pins), net names in `return_vias` and `cap_voltage`, the layer-to-plane table
if the stackup changes, the height table if parts move to the motor face, and
any waivers left from the previous revision, which should be deleted.

This was done for Mk 1.2 in December 2026, and no waiver is in force. The height
table still holds heights that were not read from a data sheet; `height_basis`
names them, and they are to be confirmed before fabrication.

## Dependence on KiCad

`--schematic` uses only `kicad-cli`. The layout checks reach `pcbnew`, KiCad's Python module, only through `kboard.py`
(`selftest.py` also uses it to build its defects). It is used because it returns
copper exactly as KiCad plots it, including pad shapes, track ends and zone fills. The KiCad developers have said this module will be
replaced by the IPC API, with KiCad 11 named as the release that removes it when
this was written (December 2026). The IPC API needs a running KiCad window.
When the module goes, `kboard.py` is the file to rewrite; `rules.py` uses only
the polygon operations and accessors it wraps.
