#!/usr/bin/env bash
# peg_codegen_refusals — a construct a generator cannot generate is a GENERATOR
# ERROR naming it, never a `// TODO` comment in a parser that compiles and then
# silently misparses (the old %prec stub kept the right operand and dropped the
# left; an unknown regex token got no matcher; a bad `$N` became a comment).
# Both generators are held to it: peg_gen_cpp and the reference peg_gen_logos.
# A %memo name must be a rule of the grammar. Two %fields keys of one slot
# must not meet on one node CODE.
# usage: run.sh <peg_gen_cpp> <peg_gen_logos>
set -u
gens=("$1" "$2"); work=$(mktemp -d); trap 'rm -rf "$work"' EXIT; bad=0
mk() {   # $1 = case, $2 = extra %tokens, $3 = %prec / %memo lines, $4 = %rules body
    cat > "$work/$1.peg" <<G
%meta { name: "rf_$1" version: "1" namespace: "rf" output: "rf_$1" }
%export { top }
%fields { CODE = 0  NAME = 1  VALUE = 2  ALIAS = 2 }
%nodes { ITEM = 1  PAIR = 2 }
%tokens { COLON = ":"  IDENT = /[a-zA-Z_][a-zA-Z0-9_]*/  $2  %skip = /[ \\t\\r\\n]+/ }
$3
%rules {
$4
}
G
}
expect() {   # $1 = case, $2 = "ok" or a message fragment the refusal must carry
    for gen in "${gens[@]}"; do
        g=$(basename "$gen")
        "$gen" "$work/$1.peg" --out-dir "$work" > "$work/$1.$g.out" 2>&1; rc=$?
        if [ "$2" = ok ]; then
            [ $rc -eq 0 ] || { echo "FAIL $1 ($g): refused a well-formed grammar"; cat "$work/$1.$g.out"; bad=1; }
        elif [ $rc -eq 0 ] || ! grep -qF -- "$2" "$work/$1.$g.out"; then
            echo "FAIL $1 ($g): expected a generator error containing: $2"; cat "$work/$1.$g.out"; bad=1
        fi
    done
}
mk ok "" "" '    top <- IDENT COLON IDENT => { CODE: PAIR, NAME: $1, VALUE: $3 }'
expect ok ok
mk prec "" "%prec { left: COLON }" '    top <- IDENT => { CODE: ITEM, NAME: $1 }'
expect prec "%prec has no code generator"
mk regex "WORD = /x{2}/" "" '    top <- WORD => { CODE: ITEM, NAME: $1 }'
expect regex "token WORD = /x{2}/: no matcher for this pattern shape"
mk capture_range "" "" '    top <- IDENT COLON IDENT => { CODE: PAIR, NAME: $1, VALUE: $4 }'
expect capture_range 'takes $4'
mk memo_unknown "" "%memo { top nosuch }" '    top <- IDENT => { CODE: ITEM, NAME: $1 }'
expect memo_unknown "%memo names 'nosuch', which is no rule of this grammar"
mk memo_ok "" "%memo { top }" '    top <- IDENT => { CODE: ITEM, NAME: $1 }'
expect memo_ok ok
mk slot_shared_ok "" "" '    top <- IDENT COLON IDENT => { CODE: PAIR, NAME: $1, VALUE: $3 } / IDENT => { CODE: ITEM, ALIAS: $1 }'
expect slot_shared_ok ok
mk slot_shared_meet "" "" '    top <- IDENT COLON IDENT => { CODE: PAIR, NAME: $1, VALUE: $3 } / IDENT => { CODE: PAIR, ALIAS: $1 }'
expect slot_shared_meet "VALUE and ALIAS share slot 2 and meet on PAIR"
if [ $bad -ne 0 ]; then exit 1; fi
echo "peg_codegen_refusals: 8 cases x 2 generators OK"
exit 0
