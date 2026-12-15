#!/usr/bin/env bash
# idl_describe_gate.sh LOGOSC PASS_DIR IDL_DIR — ADR 0064 I3. Also: a file that
# exports no interface (IDL_DIR/idl_no_export.logos) is refused.
#
# For each pass/idl_describe_*.logos (an IDL file that is also a program):
#   1. `logosc --emit-idl` (the `logos-idl` driver) prints its description
#      document; it must equal IDL_DIR/<name>.desc, whose shape was checked by
#      hand (the closure over Ref targets, the commands at their instances,
#      projections reduced, the channels apart);
#   2. its command codes, in order, must be the ones the program's `make`
#      writes, which the pass harness pins in pass/<name>.expected: two
#      producers of one number (the description and the wire), so neither file
#      is only the tool's own output.
set -u
LOGOSC=$1; PASS=$2; IDL=$3
fail=0; n=0
# A file whose interfaces are not exported describes nothing: refused, by name.
if got=$("$LOGOSC" --emit-idl "$IDL/idl_no_export.logos" 2>&1); then
    echo "FAIL idl_no_export: logosc --emit-idl accepted a file that exports no interface"; fail=1
elif ! printf '%s\n' "$got" | grep -q 'idl_no_export.logos exports no interface'; then
    echo "FAIL idl_no_export: refused for another reason:"; printf '%s\n' "$got" | head -5; fail=1
fi
for src in "$PASS"/idl_describe_*.logos; do
    name=$(basename "$src" .logos); n=$((n + 1))
    want="$IDL/$name.desc"
    got=$("$LOGOSC" --emit-idl "$src" 2>&1) || { echo "FAIL $name: logosc --emit-idl failed:"; echo "$got" | head -5; fail=1; continue; }
    if [ ! -f "$want" ]; then echo "FAIL $name: no $want"; fail=1; continue; fi
    if ! diff <(printf '%s\n' "$got") "$want" > /dev/null; then
        echo "FAIL $name: the description differs from $want:"; diff <(printf '%s\n' "$got") "$want" | head -20; fail=1; continue
    fi
    codes=$(printf '%s\n' "$got" | grep -A1 '^ *2: <Tiny> {$' | grep -oE '^ *0: [0-9]+' | grep -oE '[0-9]+$')
    wire=$(sed -n '/^stdout:$/,$p' "$PASS/$name.expected" | tail -n +2)
    if [ -z "$codes" ] || [ "$codes" != "$wire" ]; then
        echo "FAIL $name: the description's command codes are not the ones make writes:"
        diff <(printf '%s\n' "$codes") <(printf '%s\n' "$wire") | head -10; fail=1; continue
    fi
done
[ "$n" -gt 0 ] || { echo "FAIL: no pass/idl_describe_*.logos"; exit 1; }
if [ $fail = 0 ]; then echo "idl_describe: $n description(s) equal, their codes the wire's"; exit 0; fi
exit 1
