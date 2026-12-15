#!/usr/bin/env bash
# peg_spread_refusals — the `...$N` map spread of peg_gen_cpp actions: one
# well-formed grammar is accepted, and each malformed one is a GENERATOR ERROR
# naming its cause, never a parser that silently overwrites a key.
# usage: run.sh <peg_gen_cpp> <cases dir>
set -u
gen="$1"; dir="$2"; work=$(mktemp -d); trap 'rm -rf "$work"' EXIT; bad=0
mk() {   # $1 = case name, $2 = the %rules body
    cat > "$work/$1.peg" <<G
%meta { name: "sp_$1" version: "1" namespace: "sp" output: "sp_$1" }
%export { top }
%fields { CODE = 0  NAME = 1  NAME_VAR = 2  WHERE = 2  TYPE = 3  VALUE = 4  SRC_LINE = 5 }
%nodes { ITEM = 1 }
%tokens { HASH = "#"  COLON = ":"  IDENT = /[a-zA-Z_][a-zA-Z0-9_]*/  %skip = /[ \\t\\n]+/ }
%rules {
$2
}
G
}
expect() {   # $1 = case, $2 = "ok" or a message fragment the refusal must carry
    "$gen" "$work/$1.peg" --out-dir "$work" > "$work/$1.out" 2>&1; rc=$?
    if [ "$2" = ok ]; then
        [ $rc -eq 0 ] || { echo "FAIL $1: refused a well-formed spread"; cat "$work/$1.out"; bad=1; }
    elif [ $rc -eq 0 ] || ! grep -qF -- "$2" "$work/$1.out"; then
        echo "FAIL $1: expected a generator error containing: $2"; cat "$work/$1.out"; bad=1
    fi
}
slot='    name_slot <- IDENT => { NAME: $1 } / HASH IDENT => { NAME_VAR: $2 }'
mk ok "    top <- name_slot COLON IDENT => { CODE: ITEM, ...\$1, TYPE: \$3 }
$slot"
expect ok ok
mk dup_outer "    top <- name_slot COLON IDENT => { CODE: ITEM, ...\$1, NAME: \$3 }
$slot"
expect dup_outer 'sets `NAME` (key 1), which this map already sets as `NAME`'
mk dup_shared_code "    top <- name_slot COLON IDENT => { CODE: ITEM, ...\$1, WHERE: \$3 }
$slot"
expect dup_shared_code 'sets `NAME_VAR` (key 2), which this map already sets as `WHERE`'
mk two_spreads "    top <- name_slot COLON name_slot => { CODE: ITEM, ...\$1, ...\$3 }
$slot"
expect two_spreads 'which this map already sets'
mk token_not_map "    top <- IDENT COLON IDENT => { CODE: ITEM, ...\$1, TYPE: \$3 }"
expect token_not_map 'is not a rule of this grammar, so not a map'
mk alt_without_map "    top <- part COLON IDENT => { CODE: ITEM, ...\$1, TYPE: \$3 }
    part <- IDENT => { NAME: \$1 } / HASH"
expect alt_without_map "whose alternative has no map action"
if [ $bad -ne 0 ]; then exit 1; fi
echo "peg_spread_refusals: 6 cases OK"
exit 0
