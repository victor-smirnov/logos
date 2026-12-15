#!/usr/bin/env bash
# closure_dwarf_gate.sh LOGOSC FIXTURE EXPECT
#
# ADR 0053 R7 (D9): compiles FIXTURE with -g and reads the object's DWARF back
# with llvm-dwarfdump. Every closure type is a structure `{closure_env#N}`: its
# byte size and each member's name and byte offset are printed one block per
# structure, and every block of EXPECT must be among them verbatim. EXPECT is
# written by hand from rustc 1.98.1's debuginfo of the fixture's Rust twin.
#
# NO llvm-dwarfdump, NO VERDICT: an absent instrument exits 2, never 0.
set -uo pipefail

LOGOSC="${1:?usage: $0 LOGOSC FIXTURE EXPECT}"
FIXTURE="${2:?}"
EXPECT="${3:?}"

DD=""
for c in llvm-dwarfdump-20 llvm-dwarfdump; do
    if command -v "$c" > /dev/null 2>&1; then DD="$c"; break; fi
done
if [ -z "$DD" ]; then
    echo "FAIL(2): llvm-dwarfdump is not installed; this gate has no verdict without it."
    exit 2
fi

TMPD="$(mktemp -d)"
trap 'rm -rf "$TMPD"' EXIT

if ! "$LOGOSC" -g "$FIXTURE" -o "$TMPD/f.o" > "$TMPD/cc.log" 2>&1; then
    echo "FAIL: logosc -g failed on $FIXTURE"; tail -20 "$TMPD/cc.log"; exit 1
fi
if grep -qE '^(mlir_gen|sema|mono): ' "$TMPD/cc.log"; then
    echo "FAIL: logosc exited 0 but self-diagnosed:"
    grep -E '^(mlir_gen|sema|mono): ' "$TMPD/cc.log" | head -5; exit 1
fi
# The dump is written to a file first: `dwarfdump | grep -q` dies of SIGPIPE
# under pipefail (run_gendir_test.sh).
if ! "$DD" --debug-info "$TMPD/f.o" > "$TMPD/dwarf" 2> "$TMPD/dwarf.err"; then
    echo "FAIL: $DD failed:"; cat "$TMPD/dwarf.err"; exit 1
fi

# One block per closure structure: `<scope>::{closure_env#N}<args> SIZE`, then
# `  NAME OFFSET` per member; one per closure body: `fn <scope>::{closure#N}<args>`,
# then `  NAME` per parameter (ADR 0053 R8 N16, N17); each then an empty line. The
# scope is the chain of enclosing namespaces, read from the DIE nesting (a child
# is indented two columns past its parent).
awk '
    function flush() { if (blk != "") { print blk; print "" } blk = ""; }
    function qual(d,   q, k) { q = ""; for (k = 0; k < d; k++) if ((k in ns) && ns[k] != "") q = q ns[k] "::"; return q }
    function close_member() { if (inmem) { blk = blk "\n  " mname " " moff; inmem = 0 } }
    /DW_TAG_/ {
        close_member()
        d = index($0, "DW_TAG_")
        for (k in ns) if (k + 0 >= d) delete ns[k]
        if (inst && d <= idepth) { flush(); inst = 0 }
        tag = $0; sub(/.*DW_TAG_/, "", tag); sub(/[ \t].*/, "", tag)
        want = ""; cur = d
        if (tag == "namespace") { want = "ns"; next }
        if (tag == "structure_type" || tag == "subprogram") { want = tag; next }
        if (inst && kind == "s" && tag == "member" && d > idepth) { inmem = 1; mname = ""; moff = "?"; next }
        if (inst && kind == "f" && tag == "formal_parameter" && d > idepth) { inpar = 1; next }
        next
    }
    /NULL$/ { close_member(); next }
    want == "ns" && /DW_AT_name/ { match($0, /\(".*"\)/); ns[cur] = substr($0, RSTART + 2, RLENGTH - 4); want = ""; next }
    want != "" && want != "ns" && /DW_AT_name/ {
        match($0, /\(".*"\)/); nm = substr($0, RSTART + 2, RLENGTH - 4)
        if (want == "structure_type" && nm ~ /^\{closure_env#[0-9]+\}/) { flush(); blk = qual(cur) nm; inst = 1; kind = "s"; idepth = cur }
        if (want == "subprogram" && nm ~ /^\{closure#[0-9]+\}/) { flush(); blk = "fn " qual(cur) nm; inst = 1; kind = "f"; idepth = cur }
        want = ""; next
    }
    inst && kind == "s" && !inmem && /DW_AT_byte_size/ { match($0, /\(0x[0-9a-f]+\)/); blk = blk " " strtonum(substr($0, RSTART + 1, RLENGTH - 2)); next }
    inmem && /DW_AT_name/ { match($0, /\(".*"\)/); mname = substr($0, RSTART + 2, RLENGTH - 4); next }
    inmem && /DW_AT_data_member_location/ { match($0, /\(0x[0-9a-f]+\)/); moff = strtonum(substr($0, RSTART + 1, RLENGTH - 2)); next }
    inpar && /DW_AT_name/ { match($0, /\(".*"\)/); blk = blk "\n  " substr($0, RSTART + 2, RLENGTH - 4); inpar = 0; next }
    END { close_member(); flush() }
' "$TMPD/dwarf" > "$TMPD/got"

# Each EXPECT block (separated by an empty line; `#` lines are comments) must be
# one of the printed blocks.
grep -v '^#' "$EXPECT" > "$TMPD/want"
fail=0; n=0
while IFS= read -r -d $'\x1e' want; do
    [ -z "$want" ] && continue
    n=$((n + 1))
    if ! awk -v RS= -v w="$want" '$0 == w { found = 1 } END { exit !found }' "$TMPD/got"; then
        echo "MISSING closure structure:"; printf '%s\n' "$want"; fail=1
    fi
done < <(awk -v RS= -v ORS=$'\x1e' '{ print }' "$TMPD/want")
if [ "$n" -eq 0 ]; then echo "FAIL: $EXPECT holds no block"; exit 1; fi
if [ "$fail" -ne 0 ]; then
    echo "--- closure structures in the object:"; awk -v RS= '{ print; print "" }' "$TMPD/got"
    exit 1
fi
echo "PASS: $n closure blocks as expected"
exit 0
