"""Bill of materials of the fitted parts, one line per manufacturer part number.

Run with Python 3 on the list kicad-cli writes from the schematic (release.sh does both):
    kicad-cli sch export bom -o parts.csv \
        --fields 'Reference,Value,Footprint,MPN,Manufacturer,${DNP}' \
        --labels 'Reference,Value,Footprint,MPN,Manufacturer,DNP' Rotor.kicad_sch
    python bom.py parts.csv Finertia-Mk1.2-BOM.csv

kicad-cli leaves out the symbols marked "exclude from bill of materials". Parts marked
do-not-populate are left out here and printed, so the output lists what is soldered on.
The run stops if a fitted part has no part number or no manufacturer.
"""
import collections
import csv
import re
import sys

BOARDS = 5  # the second quantity column

# Footprint name to the package name printed in the list. Others print the footprint name.
PACKAGE = {
    "C_0402_1005Metric_NoSilk": "0402",
    "R_0402_1005Metric_NoSilk": "0402",
    "C_0402_RP2350_VREG": "0402",
    "C_0603_1608Metric": "0603",
    "C_0805_2012Metric": "0805",
    "C_1206_3216Metric": "1206",
    "Vishay_WSL0603_1608Metric": "0603",
    "KEMET_T521_3528_B_DensityC": "3528 (B case)",
    "D_SOD-523_DensityC": "SOD-523",
    "D_SOD-323": "SOD-323",
    "D_PowerDI-123": "PowerDI 123",
    "LED_Kingbright_APHHS1005_1.0x0.5mm": "0402 LED",
    "G125-MS10605M1R": "Gecko-SL 6-way SMT",
    "Abracon_AOTA_B201610S3R3_101_T": "2016",
    "L_Coilcraft_XAL4030-XXX": "XAL4030",
    "QFN-60-1EP_7x7mm_P0.4mm_EP3.4x3.4mm": "QFN-60 7x7",
    "TI_PWP0014_HTSSOP-14_EP2.31x2.46mm": "HTSSOP-14",
    "SOT-23-5": "SOT-23-5",
    "MR25H40MDF": "DFN-8",
    "TI_DCN0008A_SOT-23-8_2.9x1.6mm_P0.65mm": "SOT-23-8",
    "TI_DBV0006A_SOT-23-6": "SOT-23-6",
    "TPS3435_DDF": "SOT-23-8 thin",
    "TI_DDF0008A_SOT-23-8_2.9x1.6mm_P0.65mm": "SOT-23-8 thin",
    "Texas_RRW0024A_WQFN-24-1EP_3x3mm_P0.4mm_EP1.9x1.9mm": "WQFN-24 3x3",
    "Abracon_ABM8_3225_4Pad": "3225 4-pad",
}


def order(ref):
    m = re.match(r"([A-Za-z]+)(\d+)", ref)
    return (m.group(1), int(m.group(2))) if m else (ref, 0)


def main(source, target):
    with open(source, newline="", encoding="utf-8-sig") as f:
        parts = list(csv.DictReader(f))
    fitted = [p for p in parts if not p["DNP"].strip()]
    missing = [p["Reference"] for p in fitted if not p["MPN"].strip() or not p["Manufacturer"].strip()]
    if missing:
        sys.exit("no part number or manufacturer: " + " ".join(sorted(missing, key=order)))

    groups = collections.OrderedDict()
    for p in sorted(fitted, key=lambda p: order(p["Reference"])):
        groups.setdefault((p["MPN"].strip(), p["Manufacturer"].strip()), []).append(p)

    with open(target, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["Manufacturer Part Number", "Manufacturer", "Quantity per board",
                    "Quantity for %d boards" % BOARDS, "Reference designators", "Value", "Package"])
        for (mpn, maker), members in groups.items():
            values = collections.Counter(p["Value"] for p in members)
            packages = sorted({PACKAGE.get(p["Footprint"].split(":")[-1], p["Footprint"].split(":")[-1]) for p in members})
            if len(values) > 1:
                print("%s is drawn with more than one value: %s" % (mpn, ", ".join(sorted(values))))
            w.writerow([mpn, maker, len(members), BOARDS * len(members),
                        " ".join(p["Reference"] for p in members), values.most_common(1)[0][0], " / ".join(packages)])

    left_out = sorted((p["Reference"] for p in parts if p["DNP"].strip()), key=order)
    print("%d fitted parts on %d lines; not fitted and left out: %s"
          % (len(fitted), len(groups), " ".join(left_out) or "none"))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
