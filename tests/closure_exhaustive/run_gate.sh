#!/usr/bin/env bash
# run_gate.sh <smoke|full|refuse> <logosc> <lib-dir> — one tier of the closure
# generator as a gate (lt: logos_29_closure_exhaustive_<tier>, ADR 0053 R1).
#
# Asserted, in order:
#   0. the canary (the simplest program) agrees, and no compile failed for a
#      TOOLCHAIN reason (half-rebuilt archives): otherwise exit 4, no verdict;
#   1. the corpus digest equals corpus.<tier>.sha256 (the generator still
#      writes the corpus the ledger was measured on);
#   2. the failing set of the tier equals failures.ledger's rows for it, in
#      three directions: a NEW failure is red, a row whose program now agrees
#      is red (CLOSED: delete the row in the fixing commit), a row naming no
#      program is red; a row whose verdict changed (REFUSES -> CRASH) is red.
# Generated programs that disagree stay in the work directory for reading.
set -uo pipefail
TIER=${1:?usage: run_gate.sh <smoke|full|refuse> <logosc> <lib-dir>}
export LOGOSC=$(realpath "${2:?}")
export LOGOS_LIB_DIR=$(realpath "${3:?}")
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
WD=$(mktemp -d "${TMPDIR:-/tmp}/closure_exhaustive_${TIER}_XXXXXX")
python3 "$HERE/clgen.py" --tier "$TIER" --jobs 16 --workdir "$WD" \
    --digest-file "$HERE/corpus.$TIER.sha256" --ledger "$HERE/failures.ledger"
rc=$?
if [ "$rc" -eq 0 ]; then rm -rf "$WD"; else echo "work directory kept: $WD"; fi
exit $rc  # lint:exit-ok — a real process status (python3), already a byte
