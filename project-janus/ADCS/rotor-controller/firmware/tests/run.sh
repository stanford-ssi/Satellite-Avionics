#!/bin/sh
# Build the host harness, run every scenario against a DUT and compare the
# traces with tests/golden/.
#
#   tests/run.sh [--dut ref|cxx] [--regen] [--coverage] [--jobs N] [SCENARIO...]
#
#   --dut ref    reference C firmware (default)
#   --dut cxx    second DUT: the C++ port in src/ unless
#                FINERTIA_DUT_CXX_SOURCES is set (see README.md)
#   --regen      rewrite tests/golden/ from the reference C (ref only)
#   --coverage   build the DUT with clang coverage and print the line and
#                branch report for its firmware sources
#
# Build output goes to $FINERTIA_TEST_BUILD (default $TMPDIR/finertia-host-tests).
# Exit status: 0 all scenarios match and pass their checks, 1 otherwise.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
build=${FINERTIA_TEST_BUILD:-${TMPDIR:-/tmp}/finertia-host-tests}
dut=ref
regen=0
coverage=0
jobs=$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)
only=""
while [ $# -gt 0 ]; do
    case $1 in
    --dut) dut=$2; shift 2 ;;
    --regen) regen=1; shift ;;
    --coverage) coverage=1; shift ;;
    --jobs) jobs=$2; shift 2 ;;
    -h|--help) sed -n '2,15p' "$0"; exit 0 ;;
    -*) echo "unknown option $1" >&2; exit 2 ;;
    *) only="$only $1"; shift ;;
    esac
done
if [ $regen = 1 ] && [ $dut != ref ]; then
    echo "--regen writes golden traces from the reference C only" >&2
    exit 2
fi

case $dut in
ref|cxx) ;;
*) echo "unknown DUT $dut" >&2; exit 2 ;;
esac

# Default second DUT: the C++ port in src/, with app/main.cpp compiled through
# dut/cxx/main_cxx.cpp (main renamed) instead of directly.
if [ $dut = cxx ] && [ -z "${FINERTIA_DUT_CXX_SOURCES:-}" ]; then
    src=$(cd "$here/../src" && pwd)
    FINERTIA_DUT_CXX_SOURCES=$(ls "$src"/control/*.cpp "$src"/hw/*.cpp "$src"/drive/*.cpp \
        "$src"/app/*.cpp | grep -v '/app/main\.cpp$' | tr '\n' ';')
    FINERTIA_DUT_CXX_SOURCES="${FINERTIA_DUT_CXX_SOURCES}$here/dut/cxx/main_cxx.cpp;$here/dut/cxx/dut_cxx.cpp"
    FINERTIA_DUT_CXX_INCLUDES=$src
fi

cc=${CC:-/usr/bin/clang}
cxx=${CXX:-/usr/bin/clang++}
bdir=$build/$dut
cov_flag=OFF
if [ $coverage = 1 ]; then
    bdir=$build/$dut-coverage
    cov_flag=ON
fi
cmake -S "$here" -B "$bdir" -G Ninja -DCMAKE_C_COMPILER="$cc" -DCMAKE_CXX_COMPILER="$cxx" \
    -DFINERTIA_COVERAGE=$cov_flag \
    ${FINERTIA_DUT_CXX_SOURCES:+"-DFINERTIA_DUT_CXX_SOURCES=$FINERTIA_DUT_CXX_SOURCES"} \
    ${FINERTIA_DUT_CXX_INCLUDES:+"-DFINERTIA_DUT_CXX_INCLUDES=$FINERTIA_DUT_CXX_INCLUDES"} \
    >/dev/null
ninja -C "$bdir" >/dev/null
harness=$bdir/harness_$dut
out=$bdir/traces
rm -rf "$out"
mkdir -p "$out"

if [ -z "$only" ]; then
    # A coverage build would otherwise write default.profraw into the
    # current directory.
    only=$(LLVM_PROFILE_FILE="$bdir/list.profraw" "$harness" --list | cut -f1)
fi

start=$(date +%s)
# One process per scenario; the profile name keeps coverage runs apart.
echo $only | tr ' ' '\n' | xargs -P "$jobs" -I{} sh -c \
    'LLVM_PROFILE_FILE="$1/{}.profraw" "$2" --scenario {} --out "$1/{}.trace" 2>"$1/{}.err"; echo $? >"$1/{}.rc"' \
    sh "$out" "$harness"
elapsed=$(( $(date +%s) - start ))

fail=0
[ $regen = 0 ] || mkdir -p "$here/golden"
if [ $regen = 0 ] && [ ! -d "$here/golden" ]; then
    echo "tests/golden/ is missing: run tests/run.sh --regen once to write it" >&2
    exit 1
fi
for s in $only; do
    rc=$(cat "$out/$s.rc")
    trace=$out/$s.trace
    status=ok
    if [ "$rc" != 0 ]; then
        status="harness exit $rc: $(tail -1 "$out/$s.err")"
    elif grep -q '^CHECK .* FAIL ' "$trace"; then
        status="check failed: $(grep -m1 '^CHECK .* FAIL ' "$trace")"
    fi
    if [ $regen = 1 ]; then
        gzip -n -9 -c "$trace" >"$here/golden/$s.trace.gz"
        [ "$status" = ok ] || { echo "$s: $status"; fail=1; }
        continue
    fi
    if [ ! -f "$here/golden/$s.trace.gz" ]; then
        echo "$s: no golden trace"
        fail=1
        continue
    fi
    if ! "$bdir/tracecmp" "$here/golden/$s.trace.gz" "$trace" >"$out/$s.cmp"; then
        echo "$s: MISMATCH"
        sed 's/^/    /' "$out/$s.cmp"
        fail=1
    elif [ "$status" != ok ]; then
        echo "$s: $status"
        fail=1
    else
        echo "$s: match"
    fi
done
echo "scenarios: $(echo $only | wc -w | tr -d ' '), wall time ${elapsed} s, traces in $out"

if [ $coverage = 1 ]; then
    if [ $dut = ref ]; then
        cov_files="$here/reference/drive.c $here/reference/main.c"
    else
        # Every firmware source and header of the second DUT, not the adapter.
        cov_files=""
        for d in $(echo "${FINERTIA_DUT_CXX_INCLUDES}" | tr ';' ' '); do
            cov_files="$cov_files $(ls "$d"/control/* "$d"/hw/* "$d"/drive/* "$d"/app/* 2>/dev/null)"
        done
    fi
    xcrun llvm-profdata merge -sparse "$out"/*.profraw -o "$out/all.profdata"
    xcrun llvm-cov report "$harness" -instr-profile="$out/all.profdata" \
        -show-branch-summary $cov_files
    xcrun llvm-cov show "$harness" -instr-profile="$out/all.profdata" -show-branches=count \
        $cov_files >"$out/coverage.txt"
    echo "annotated source: $out/coverage.txt"
fi
exit $fail
