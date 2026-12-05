#!/bin/sh
# Run the board checks. Uses KiCad's own Python (for its board module) and kicad-cli.
# Override the locations with KICAD_PYTHON and KICAD_CLI.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
mac=/Applications/KiCad/KiCad.app/Contents
py=${KICAD_PYTHON:-}
cli=${KICAD_CLI:-}
if [ -z "$py" ]; then
    if [ -x "$mac/Frameworks/Python.framework/Versions/Current/bin/python3" ]; then
        py="$mac/Frameworks/Python.framework/Versions/Current/bin/python3"
    else
        py=python3
    fi
fi
if [ -z "$cli" ]; then
    if [ -x "$mac/MacOS/kicad-cli" ]; then cli="$mac/MacOS/kicad-cli"; else cli=kicad-cli; fi
fi
script=${FINERTIA_CHECK_SCRIPT:-run.py}
# KiCad's libraries print two harmless start-up messages on stderr; drop those, keep the rest.
err=$(mktemp)
status=0
"$py" "$here/$script" --kicad-cli "$cli" "$@" 2>"$err" || status=$?
grep -v -e 'create wxApp before calling this' -e '^Fontconfig warning' -e 'Adding duplicate image handler' "$err" >&2 || true
rm -f "$err"
exit $status
