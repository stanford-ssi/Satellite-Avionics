"""Run the board checks on a temporary copy of the KiCad project.

Run through checks/run.sh, which finds KiCad's Python and kicad-cli.
Exit status is 0 when no check outside config "advisory" reports an error.
"""
import argparse
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

COPY = ("*.kicad_pcb", "*.kicad_sch", "*.kicad_pro", "*.kicad_dru", "*.kicad_sym", "fp-lib-table", "sym-lib-table")


def copy_project(project, dest):
    for pattern in COPY:
        for f in project.glob(pattern):
            if not f.name.startswith(("~", "_autosave")):
                shutil.copy2(f, dest / f.name)
    for d in project.glob("*.pretty"):
        shutil.copytree(d, dest / d.name)


def erc_report(cli, work, cfg):
    """ERC as KiCad itself reports it."""
    sch, erc = work / cfg["schematic"], work / "erc.json"
    subprocess.run([cli, "sch", "erc", "--format", "json", "--severity-all", "-o", str(erc), str(sch)],
                   capture_output=True, text=True)
    if not erc.exists():
        return [("error", "kicad-cli did not produce an ERC report")]
    e = json.loads(erc.read_text())
    found = [v for s in e.get("sheets", []) for v in s.get("violations", [])]
    out = [("error" if found else "note", "ERC violations: %d" % len(found))]
    for v in found[:10]:
        out.append(("note", "  %s: %s" % (v.get("type"), v.get("description"))))
    return out


def drc_report(cli, work, cfg):
    """DRC and schematic parity as KiCad itself reports them."""
    out = []
    pcb, drc = work / cfg["board"], work / "drc.json"
    subprocess.run([cli, "pcb", "drc", "--format", "json", "--severity-all", "--schematic-parity",
                    "-o", str(drc), str(pcb)], capture_output=True, text=True)
    if not drc.exists():
        return [("error", "kicad-cli did not produce a DRC report")]
    d = json.loads(drc.read_text())
    counts = {
        "DRC violations": len(d.get("violations", [])),
        "unconnected items": len(d.get("unconnected_items", [])),
        "schematic parity differences": len(d.get("schematic_parity", [])),
    }
    for name, n in counts.items():
        out.append(("error" if n else "note", "%s: %d" % (name, n)))
    for v in (d.get("violations", []) + d.get("unconnected_items", []) + d.get("schematic_parity", []))[:10]:
        out.append(("note", "  %s: %s" % (v.get("type"), v.get("description"))))
    return out


def kicad_reports(cli, work, cfg):
    """ERC, DRC and schematic parity as KiCad itself reports them."""
    return erc_report(cli, work, cfg) + drc_report(cli, work, cfg)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--project", type=Path, default=HERE.parent)
    ap.add_argument("--config", type=Path, default=HERE / "config.json")
    ap.add_argument("--kicad-cli", default="kicad-cli")
    ap.add_argument("--only", help="comma-separated check names")
    ap.add_argument("--board", type=Path, help="check this board file instead of the project's")
    ap.add_argument("--json", type=Path, help="also write the findings to this file")
    ap.add_argument("--schematic", action="store_true",
                    help="check the schematic only: ERC, capacitor voltage and team parts, read from the netlist")
    args = ap.parse_args()

    cfg = json.loads(args.config.read_text(encoding="utf-8"))
    project = args.project.resolve()
    import rules

    with tempfile.TemporaryDirectory(prefix="finertia-checks-") as tmp:
        work = Path(tmp)
        copy_project(project, work)
        if args.schematic:
            # A changed schematic can be checked before the board is updated from it.
            import schparts
            parts = schparts.parts(schparts.export_netlist(args.kicad_cli, work / cfg["schematic"], work / "sch.net"))
            board = None
            checks = [
                ("kicad", "KiCad ERC", lambda: erc_report(args.kicad_cli, work, cfg)),
                ("cap_voltage", "Capacitor voltage against rating", lambda: rules.cap_voltage(board, parts, cfg["cap_voltage"])),
                ("team_parts", "Passives against the team lists", lambda: rules.team_parts(board, parts, cfg["team_parts"], project)),
                ("doc_numbers", "Numbers quoted in the documents", lambda: rules.doc_numbers(cfg["doc_numbers"], project)),
            ]
            print("Schematic only: %d parts read from the netlist. The layout checks did not run." % len(parts))
        else:
            import kboard
            if args.board:
                shutil.copy2(args.board, work / cfg["board"])
            board = kboard.Board(work / cfg["board"])
            items, parts = board.items(), board.parts()
            checks = [
                ("kicad", "KiCad ERC, DRC and parity", lambda: kicad_reports(args.kicad_cli, work, cfg)),
                ("weak_joins", "Copper joined only by a sliver", lambda: rules.weak_joins(board, items, cfg["weak_joins"])),
                ("keepouts", "Copper inside keep-out areas", lambda: rules.keepouts(board, items, cfg["keepouts"])),
                ("return_vias", "Ground via beside reference changes", lambda: rules.return_vias(board, items, cfg["return_vias"])),
                ("track_loops", "Same-net loops of track", lambda: rules.track_loops(board, items, cfg["track_loops"])),
                ("path_width", "Width of supply paths", lambda: rules.path_width(board, items, cfg["path_width"])),
                ("cap_voltage", "Capacitor voltage against rating", lambda: rules.cap_voltage(board, parts, cfg["cap_voltage"])),
                ("heights", "Part height on the motor face", lambda: rules.heights(board, parts, cfg["heights"])),
                ("team_parts", "Passives against the team lists", lambda: rules.team_parts(board, parts, cfg["team_parts"], project)),
                ("doc_numbers", "Numbers quoted in the documents", lambda: rules.doc_numbers(cfg["doc_numbers"], project)),
            ]
        only = set(args.only.split(",")) if args.only else None
        advisory, failed, report = set(cfg.get("advisory", [])), [], {}
        for name, title, fn in checks:
            if only and name not in only:
                continue
            findings = fn()
            errors = [t for level, t in findings if level == "error"]
            status = "pass" if not errors else ("advisory" if name in advisory else "FAIL")
            if status == "FAIL":
                failed.append(name)
            report[name] = {"status": status, "findings": findings}
            print("\n[%s] %s (%s)" % (status, title, name))
            for level, text in findings:
                print("  %s %s" % ("!!" if level == "error" else "  ", text))
        print("\n%s" % ("All required checks pass." if not failed else "Failed: " + ", ".join(failed)))
        if args.json:
            args.json.write_text(json.dumps(report, indent=1))
        return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
