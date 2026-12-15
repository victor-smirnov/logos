#!/usr/bin/env bash
# idl_hrpc_demo_gate.sh DEMO_DIR BUILD_DIR — an IDL demo (examples/idl_hrpc,
# examples/idl_pipeline, examples/idl_schemas), run as shipped: run.sh builds the Logos server and the
# C++ client (over the header logos-idl --cxx writes) and runs them as two
# processes over an HRPC session; their output, without times (TIME=0) and with
# the port masked, must equal DEMO_DIR/expected.txt (values derived by hand in
# client.cpp).
set -u
DEMO=$1; B=$2
NAME=$(basename "$DEMO")
export TIME=0
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
if ! "$DEMO/run.sh" "$B" "$T" > "$T/out" 2> "$T/err"; then
    echo "FAIL $NAME demo: run.sh exited non-zero:"; tail -n 20 "$T/err" "$T/out"; exit 1
fi
if [ -s "$T/err" ]; then echo "FAIL $NAME demo: diagnostics on stderr:"; head -20 "$T/err"; exit 1; fi
sed -E 's/127\.0\.0\.1:[0-9]+/127.0.0.1:PORT/' "$T/out" > "$T/got"
if ! diff "$T/got" "$DEMO/expected.txt" > "$T/diff"; then
    echo "FAIL $NAME demo: the output differs from $DEMO/expected.txt:"; cat "$T/diff"; exit 1
fi
echo "$NAME demo: the client and the server agree over HRPC, two processes"
