#!/bin/sh
# Seed one defect per check into a temporary copy and confirm each check reports it.
here=$(cd "$(dirname "$0")" && pwd)
FINERTIA_CHECK_SCRIPT=selftest.py exec "$here/run.sh" "$@"
