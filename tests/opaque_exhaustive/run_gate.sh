#!/usr/bin/env bash
# run_gate.sh <smoke|full|refuse> <logosc> <lib-dir> — one tier of the opaque-type
# generator as a gate (lt: logos_33_opaque_exhaustive_<tier>, ADR 0058 G0).
#
# Asserted, in order:
#   0. the canary (an RPIT program, ADR 0041) agrees, and no compile failed for a
#      TOOLCHAIN reason: otherwise exit 4, no verdict;
#   1. the corpus digest equals corpus.<tier>.sha256;
#   2. the refuse tier: rustc refuses each template with the hand-written code,
#      and runs each twin and each ok_ program;
#   3. the failing set of the tier equals failures.ledger's rows for it, in
#      three directions (NEW, CLOSED, CHANGED, ORPHAN).
set -uo pipefail
TIER=${1:?usage: run_gate.sh <smoke|full|refuse> <logosc> <lib-dir>}
export LOGOSC=$(realpath "${2:?}")
export LOGOS_LIB_DIR=$(realpath "${3:?}")
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
WD=$(mktemp -d "${TMPDIR:-/tmp}/opaque_exhaustive_${TIER}_XXXXXX")
python3 "$HERE/opaquegen.py" --tier "$TIER" --jobs 16 --workdir "$WD" \
    --digest-file "$HERE/corpus.$TIER.sha256" --ledger "$HERE/failures.ledger"
rc=$?
if [ "$rc" -eq 0 ]; then rm -rf "$WD"; else echo "work directory kept: $WD"; fi
exit $rc  # lint:exit-ok — a real process status (python3), already a byte
