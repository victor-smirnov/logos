#!/usr/bin/env bash
# peg_node_code_refusals — a %nodes code names one node. A grammar giving two
# nodes one code is a GENERATOR ERROR naming both (it was ARR_LEN / QUOTE_ITEM =
# 200 in logos.peg: every walker testing QUOTE_ITEM also stopped at ARR_LEN);
# distinct codes and shared %fields keys (a slot, by design) are accepted, and no
# committed grammar repeats a node code.
# Both generators are held to it: peg_gen_cpp and the reference peg_gen_logos.
# usage: run.sh <peg_gen_cpp> <peg_gen_logos> <grammar dir>...
set -u
gens=("$1" "$2"); shift 2; work=$(mktemp -d); trap 'rm -rf "$work"' EXIT; bad=0
mk() {   # $1 = case name, $2 = the %nodes body
    cat > "$work/$1.peg" <<G
%meta { name: "nc_$1" version: "1" namespace: "nc" output: "nc_$1" }
%export { top }
%fields { CODE = 0  NAME = 1  NAME_VAR = 1 }
%nodes { $2 }
%tokens { IDENT = /[a-zA-Z_][a-zA-Z0-9_]*/  %skip = /[ \\t\\r\\n]+/ }
%rules {
    top <- IDENT => { CODE: ITEM, NAME: \$1 }
}
G
}
expect() {   # $1 = case, $2 = "ok" or a message fragment the refusal must carry
    for gen in "${gens[@]}"; do
        g=$(basename "$gen")
        "$gen" "$work/$1.peg" --out-dir "$work" > "$work/$1.$g.out" 2>&1; rc=$?
        if [ "$2" = ok ]; then
            [ $rc -eq 0 ] || { echo "FAIL $1 ($g): refused distinct node codes"; cat "$work/$1.$g.out"; bad=1; }
        elif [ $rc -eq 0 ] || ! grep -qF -- "$2" "$work/$1.$g.out"; then
            echo "FAIL $1 ($g): expected a generator error containing: $2"; cat "$work/$1.$g.out"; bad=1
        fi
    done
}
mk ok "ITEM = 1  OTHER = 2"
expect ok ok
mk dup "ITEM = 1  OTHER = 1"
expect dup "of 'OTHER' is already the code of 'ITEM'"
n=0
for g in $(find "$@" -name "*.peg" | sort); do
    # Logos-backend-only grammars (a %schema without codes) are refused by the C++
    # backend for that; the property here is that no grammar repeats a node code.
    "${gens[0]}" "$g" --out-dir "$work" > "$work/g.out" 2>&1
    if grep -qF "is already the code of" "$work/g.out"; then echo "FAIL $(basename "$g"): duplicate node code"; cat "$work/g.out"; bad=1; fi
    n=$((n + 1))
done
if [ $bad -ne 0 ]; then exit 1; fi
echo "peg_node_code_refusals: 2 cases + $n grammars OK"
exit 0
