#!/usr/bin/env bash
# global_allocator_graph_gate — one `#[global_allocator]` in the crate graph (ADR 0056 R2c, D3).
#
#   global_allocator_graph_gate.sh <logosc> <lib-dir> <repo> <work-dir>
#
# rustc 1.98.1 refuses a second global allocator across crates (texts measured with two rlibs and
# `--extern`). Each archive that defines one carries `@global_allocator` in its `.pkgi`.
#  1. galloc-a and galloc-b each build, and their `.pkgi` carries the line.
#  2. a program using galloc-a allocates through galloc-a's allocator (its Box is counted).
#  3. a program using both: "the `#[global_allocator]` in galloc-a conflicts with global allocator in: galloc-b".
#  4. a program defining its own and using galloc-a: "the `#[global_allocator]` in this crate conflicts
#     with global allocator in: galloc-a".
set -uo pipefail
LOGOSC="${1:?logosc}"
LIBDIR="$(realpath "${2:?stdlib bin dir}")"
REPO="$(realpath "${3:?repo}")"
WORK="$(realpath -m "${4:?work dir}")"
fail() { echo "FAIL: $*"; exit 1; }
rm -rf "$WORK" && mkdir -p "$WORK/tmp" || fail "cannot make $WORK"
export TMPDIR="$WORK/tmp"
G=tests/logos/galloc

for m in a b; do
    ( cd "$REPO" && "$LOGOSC" --emit-module "$G/$m/galloc-$m.module" -L "$LIBDIR" -o "$WORK/libgalloc-$m.a" ) \
        > "$WORK/$m.log" 2>&1 || { tail -5 "$WORK/$m.log"; fail "building libgalloc-$m.a"; }
    ar t "$WORK/libgalloc-$m.a" > "$WORK/$m.members" || fail "listing libgalloc-$m.a"
    ar p "$WORK/libgalloc-$m.a" "$(grep '\.pkgi$' "$WORK/$m.members")" > "$WORK/$m.pkgi" || fail "reading libgalloc-$m.a's .pkgi"
    strings "$WORK/$m.pkgi" > "$WORK/$m.pkgi.txt"
    grep -qx '@global_allocator' "$WORK/$m.pkgi.txt" \
        || fail "libgalloc-$m.a: no @global_allocator line in its .pkgi"
done
echo "archives: galloc-a and galloc-b each record their global allocator"

"$LOGOSC" -c "$REPO/$G/use_one.logos" -l "$WORK/libgalloc-a.a" -L "$WORK" -o "$WORK/one.o" > "$WORK/one.log" 2>&1 \
    || { tail -5 "$WORK/one.log"; fail "the program using galloc-a"; }
cc "$WORK/one.o" -Wl,--start-group "$WORK/libgalloc-a.a" "$LIBDIR"/*.a -Wl,--end-group -lpthread -lm -lstdc++ \
    -Wl,--gc-sections -Wl,--allow-multiple-definition -o "$WORK/one" || fail "linking the program using galloc-a"
out=$("$WORK/one")
[ "$out" = "7 true" ] || fail "the program using galloc-a printed '$out', expected '7 true' (its Box not counted by galloc-a)"
echo "dependency: a Box allocates through galloc-a's allocator"

refused() {  # <program> <text>
    "$LOGOSC" -c "$REPO/$G/$1.logos" -l "$WORK/libgalloc-a.a" -l "$WORK/libgalloc-b.a" -L "$WORK" -o "$WORK/tmp/x.o" > "$WORK/$1.log" 2>&1 && fail "$1 was accepted"
    grep -qF -- "$2" "$WORK/$1.log" || { cat "$WORK/$1.log"; fail "$1 refused without: $2"; }
}
refused use_both 'the `#[global_allocator]` in galloc-a conflicts with global allocator in: galloc-b'
refused use_own 'the `#[global_allocator]` in this crate conflicts with global allocator in: galloc-a'
echo "graph: two dependencies, and a dependency and the program, are refused with rustc's texts"
echo "OK"
