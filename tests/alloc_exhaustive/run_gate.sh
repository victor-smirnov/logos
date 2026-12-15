#!/usr/bin/env bash
# run_gate.sh <smoke|full|refuse> <logosc> <lib-dir> — one tier of the allocator
# generator as a gate (lt: logos_32_alloc_exhaustive_<tier>, ADR 0056 G0).
#
# Asserted, in order:
#   0. the canary (logos_31's simplest program under this generator's headers,
#      `#![feature(allocator_api)]` included) agrees, and no compile failed for a
#      TOOLCHAIN reason: otherwise exit 4, no verdict;
#   1. the hard facts of ADR 0056 D7 (a)-(c) hold once their row has landed (a
#      row lands by its probe); a fact of a row not landed yet is PENDING, printed;
#   2. the corpus digest equals corpus.<tier>.sha256;
#   3. the refuse tier: rustc refuses each template with the hand-written code;
#   4. the failing set of the tier equals failures.ledger's rows for it, in
#      three directions (NEW, CLOSED, CHANGED, ORPHAN), valgrind on the layout /
#      count / DROP cells that run.
set -uo pipefail
TIER=${1:?usage: run_gate.sh <smoke|full|refuse> <logosc> <lib-dir>}
export LOGOSC=$(realpath "${2:?}")
export LOGOS_LIB_DIR=$(realpath "${3:?}")
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
WD=$(mktemp -d "${TMPDIR:-/tmp}/alloc_exhaustive_${TIER}_XXXXXX")
python3 "$HERE/allocgen.py" --tier "$TIER" --jobs 16 --workdir "$WD" \
    --digest-file "$HERE/corpus.$TIER.sha256" --ledger "$HERE/failures.ledger"
rc=$?
if [ "$rc" -eq 0 ]; then rm -rf "$WD"; else echo "work directory kept: $WD"; fi
exit $rc  # lint:exit-ok — a real process status (python3), already a byte
