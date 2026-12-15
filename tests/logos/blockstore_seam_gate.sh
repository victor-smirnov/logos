#!/usr/bin/env bash
# blockstore_seam_gate.sh REPO_ROOT
#
# ADR 0039 M7 seam: a stored block reference is a store CELL, and only the
# store turns it into a handle (`resolve_at`) or accounts for it (`share` /
# `retire` / `drop_tree`, `block_privatize`). The memory store happens to use
# the address as the id, so a direct cast or a direct rc bump still WORKS
# there — which is exactly why it has to be refused mechanically: every such
# site is invisible on the in-memory store and wrong on any other.
#
# STORE side (allowed): the files that ARE the memory store or the generic seam.
#   mem/bt/node.logos      the node header: rc, alloc/init/grow/free, node_copy_region
#   mem/bt/memstore.logos  MemBlocks / MemorySnapshot: the BlockStore impls
#   mem/bt/blockptr.logos  the seam itself (block_cell/block_retire/block_alloc/block_grow/block_free/block_privatize)
#   mem/bt/check.logos     memory-store diagnostics, reached only from memstore
#   mem/bt/dump.logos      memory-store diagnostics, reached only from memstore
# The last two are exempt only while that holds: clause C checks it, so a new
# caller outside the store turns the gate red instead of widening the hole.
#
# A  outside the store side: no call of tree_release / node_inc_rc /
#    node_dec_rc / node_set_rc / node_copy_region / node_alloc / node_init /
#    node_set_extent / node_free / node_grow — a block is allocated, resized and freed only by its store
#    (ADR 0040 B1).
# B  outside the store side: no cell read cast to a pointer — a column read
#    is the two-argument `.get(col, i)`; a one-argument `Cell::get()` is not one.
# C  the public check/dump walkers are called only from the store side.
#
# Every clause carries a canary through the same scan, in the same run.
set -u
root=$1
std=$root/stdlib
allow='^(mem/bt/node|mem/bt/memstore|mem/bt/blockptr|mem/bt/check|mem/bt/dump)\.logos$'
diag_allow='^(mem/bt/memstore|mem/bt/check|mem/bt/dump)\.logos$'
re_a='\b(tree_release|tree_release_tracked|node_inc_rc|node_dec_rc|node_set_rc|node_copy_region|node_alloc|node_init|node_set_extent|node_free|node_grow)\('
re_b='\.get\([^,();]+,[^;]*\)[[:space:]]*as[[:space:]]+\*mut[[:space:]]+u8'
re_c='\b(check_tree|check_tree_keyed|check_tree_report|tree_dump|tree_dump_string|path_dump|path_dump_string|node_dump)\('

# scan DIR ALLOW_RE PATTERN -> prints "file:line: text" for code (non-comment) hits
scan() {
    local dir=$1 al=$2 pat=$3
    (cd "$dir" && find . -name '*.logos' | sed 's#^\./##' | sort | while read -r f; do
        [[ $f =~ $al ]] && continue
        grep -nE "$pat" "$f" | grep -vE '^[0-9]+:[[:space:]]*//' | sed "s#^#$f:#"
    done)
}

fail=0
for clause in A B C; do
    case $clause in
        A) pat=$re_a; al=$allow ;;
        B) pat=$re_b; al=$allow ;;
        C) pat=$re_c; al=$diag_allow ;;
    esac
    hits=$(scan "$std" "$al" "$pat")
    if [ -n "$hits" ]; then
        echo "FAIL clause $clause: outside the store side:"; echo "$hits" | sed 's/^/    /'; fail=1
    else
        echo "clause $clause: clean"
    fi
    # canary: a planted violation in a scratch tree must be found by the same scan
    tmp=$(mktemp -d)
    mkdir -p "$tmp/mem/bt"
    case $clause in
        A) echo '    unsafe { tree_release(p, 0u32); }' > "$tmp/mem/bt/canary.logos" ;;
        B) echo '    let c: *mut u8 = cb.get(0u32, i) as *mut u8;' > "$tmp/mem/bt/canary.logos" ;;
        C) echo '    let s: String = tree_dump_string(r, 1u32);' > "$tmp/mem/bt/canary.logos" ;;
    esac
    echo '    // tree_release(p, 0u32); a comment is not a call' >> "$tmp/mem/bt/canary.logos"
    n=$(scan "$tmp" "$al" "$pat" | wc -l)
    rm -rf "$tmp"
    if [ "$n" != 1 ]; then echo "FAIL canary $clause: planted 1 violation (+1 comment), scan found $n"; fail=1; fi
done
if [ $fail = 0 ]; then
    echo "blockstore_seam_gate: OK (3 clauses, 3 canaries caught)"
    exit 0
fi
exit 1
