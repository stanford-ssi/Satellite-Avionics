#!/bin/sh
# Fabrication and assembly files for the board revision in this tree.
#
#   fabrication/release.sh "Mk 1.2"
#
# Run with KiCad closed. The argument must equal the revision in the board's
# title block, which is the tag every Gerber carries. The project's own checks,
# ERC and DRC must pass before anything is plotted. kicad-cli works on a
# temporary copy, so the project files are only read.
#
# Written to fabrication/, with the revision in each name:
#   Gerbers-and-drill.zip        thirteen Gerbers, two Excellon files, job file
#   BOM.csv                      fitted parts by manufacturer part number
#   placement-shaft-face.pos     KiCad ASCII placement list, front layer
#   placement-motor-face.pos     the same for the back layer, X negated
#   assembly.pdf                 both faces with reference designators
#   holder.stl, holder.pdf       printable holder for the LumenPnP and its drawing
# and to review/: the ERC and DRC reports of the plotted files and the schematic as a PDF.
#
# The placement lists are written for OpenPnP's KiCad import. Positions are millimetres
# from the board's drill and place origin, which is set on the lower-left corner of the
# outline as seen from the front. On the back layer X is negated; that importer reverses
# the sign of X on every bottom row. The Gerber and drill files keep the page origin.
#
# Needs KiCad 10 (kicad-cli and its Python with Matplotlib and SciPy), Python 3, rsync, zip.
set -eu

rev=${1:?usage: fabrication/release.sh "Mk 1.2"}
tag=$(printf %s "$rev" | tr -d ' ')
KICAD=${KICAD:-/Applications/KiCad/KiCad.app/Contents}
cli=$KICAD/MacOS/kicad-cli
kpy=$KICAD/Frameworks/Python.framework/Versions/Current/bin/python3
here=$(cd "$(dirname "$0")/.." && pwd)
out=$here/fabrication
name=Finertia-$tag

if [ -n "$(find "$here" -maxdepth 1 -name '~*.lck')" ]; then
    echo "KiCad has the project open; close it first" >&2
    exit 1
fi
for f in Rotor.kicad_pcb Rotor.kicad_sch; do
    grep -q "(rev \"$rev\")" "$here/$f" || { echo "$f does not carry revision $rev in its title block" >&2; exit 1; }
done
grep -q "(aux_axis_origin " "$here/Rotor.kicad_pcb" || {
    echo "Rotor.kicad_pcb has no drill and place origin; set it on the lower-left corner of the outline" >&2
    exit 1
}

"$here/checks/run.sh"

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
rsync -a --exclude .git --exclude firmware --exclude production --exclude review --exclude fabrication \
    --exclude '*-backups' --exclude '~*' --exclude '*.step' --exclude __pycache__ "$here/" "$work/p/"
cd "$work/p"

"$cli" sch erc --severity-all --exit-code-violations --format json -o "$work/erc.json" Rotor.kicad_sch
"$cli" pcb drc --schematic-parity --severity-all --refill-zones --exit-code-violations --format json \
    -o "$work/drc.json" Rotor.kicad_pcb

# The stored copper fills are plotted. --check-zones refills them first if they are stale;
# DRC above has already checked the board with fresh fills.
mkdir "$work/gerbers"
"$cli" pcb export gerbers --check-zones -o "$work/gerbers/" \
    -l F.Cu,In1.Cu,In2.Cu,In3.Cu,In4.Cu,B.Cu,F.Paste,B.Paste,F.SilkS,B.SilkS,F.Mask,B.Mask,Edge.Cuts Rotor.kicad_pcb
"$cli" pcb export drill -o "$work/gerbers/" --format excellon --excellon-separate-th --excellon-units mm \
    --excellon-zeros-format decimal --drill-origin absolute Rotor.kicad_pcb
[ "$(ls "$work/gerbers" | wc -l | tr -d ' ')" = 16 ] || { echo "expected 16 files in the archive" >&2; exit 1; }
if grep -L "TF.ProjectId,.*,$rev\*" "$work"/gerbers/Rotor-*.g* | grep -v gbrjob | grep -q .; then
    echo "a Gerber does not carry revision $rev" >&2
    exit 1
fi

for side in front:shaft back:motor; do
    "$cli" pcb export pos --side "${side%%:*}" --smd-only --exclude-dnp --units mm --format ascii \
        --use-drill-file-origin --bottom-negate-x \
        -o "$work/$name-placement-${side##*:}-face.pos" Rotor.kicad_pcb
done
# Every part lies right of and above the origin, so a wrong origin or sign shows here.
awk '!/^#/ && NF && ($(NF-3) < 0 || $(NF-2) < 0) { bad = 1 } END { exit bad }' "$work/$name-placement-shaft-face.pos" &&
    awk '!/^#/ && NF && ($(NF-3) > 0 || $(NF-2) < 0) { bad = 1 } END { exit bad }' "$work/$name-placement-motor-face.pos" || {
    echo "a placement lies outside the quadrant the origin implies" >&2
    exit 1
}

"$cli" sch export bom -o "$work/parts.csv" \
    --fields 'Reference,Value,Footprint,MPN,Manufacturer,${DNP}' \
    --labels 'Reference,Value,Footprint,MPN,Manufacturer,DNP' Rotor.kicad_sch
python3 "$out/bom.py" "$work/parts.csv" "$work/$name-BOM.csv"
"$kpy" "$out/assembly_drawing.py" Rotor.kicad_pcb "$work/$name-assembly.pdf"
# The holder is drawn from its own dimensions. --board stops the release if this board no longer fits it.
"$kpy" "$out/holder.py" "$work/$name-holder.stl" --drawing "$work/$name-holder.pdf" --board Rotor.kicad_pcb --revision "$rev"
"$cli" sch export pdf -o "$work/$name-schematic.pdf" Rotor.kicad_sch

rm -f "$out/$name-Gerbers-and-drill.zip"
(cd "$work/gerbers" && zip -q -X "$out/$name-Gerbers-and-drill.zip" ./*)
cp "$work/$name-BOM.csv" "$work/$name-assembly.pdf" "$work"/$name-placement-*.pos "$work"/$name-holder.* "$out/"
cp "$work/erc.json" "$here/review/$name-erc.json"
cp "$work/drc.json" "$here/review/$name-drc.json"
cp "$work/$name-schematic.pdf" "$here/review/"
echo "wrote $name files to fabrication/, and the reports and schematic PDF to review/"
