#!/usr/bin/env bash
# run.sh [smoke|full|refuse|all] [extra dyngen.py args...]
#
# One tier of the trait-object generator. Not a gate: the exit code is 1 when
# any program disagrees with rustc, 0 when all agree.
#
#   LOGOSC        compiler under test   (default: build/bin/logosc of this checkout)
#   LOGOS_LIB_DIR its stdlib archives   (default: <logosc>/../lib/logos)
#   RUSTC         the oracle            (default: /home/logos/.cargo/bin/rustc, 1.98.1)
#
# A run against build/ while someone rebuilds it measures a moving target:
# copy bin/logosc and lib/logos/*.a somewhere first and point LOGOSC there
# (logosc finds ../lib/logos next to itself). The run prints `logosc --version`
# at the start and warns if it changed by the end.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
TIER=${1:-smoke}
shift || true
if [ "$TIER" = all ]; then
    rc=0
    for t in smoke full refuse; do
        python3 "$HERE/dyngen.py" --tier "$t" "$@" || rc=1
    done
    exit $rc  # lint:exit-ok — rc is 0 or 1, set above
fi
exec python3 "$HERE/dyngen.py" --tier "$TIER" "$@"
