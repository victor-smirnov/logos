#!/usr/bin/env bash
# tier_order_gate — an unrelated module added to a tier leaves every symbol the
# tier already defined unchanged.
#
#   tier_order_gate.sh <logosc> <lib-dir> <repo> <work-dir>
#
# THE DEFECT. Within one `use` cycle, packages are lowered in load order, and
# lower_impl_block hosted a generic impl's methods on the target struct's
# template only if that template was ALREADY lowered. A foreign impl
# (`impl<T: Debug> Debug for Vec<T>` in logos.mem.fmt) lowered before Vec's
# own module kept its methods as free templates, and mono then named their
# instances by the free template (`fmt$$Vec__fmt__..__u8`) instead of by the
# struct instance (`vec$$Vec$..$G1$u8__fmt__..`). A module that only `use`s
# the struct's package moves that package earlier in load order, so adding
# logos.mem.algebra.measure (branch deem) renamed Vec Debug instances and
# dropped others from the mem ABI. Rust: an instance's symbol is a function of
# the item and its arguments, never of what else is in the crate.
#
# WHAT IS ASSERTED. tests/logos/tier_order/tier is a module of two packages in
# one cycle: ug.show (trait Show, `impl<T: Show> Show for Bx<T>`) and ug.zb
# (struct Bx<T>), each instantiating Bx<_>::show. Built alone, ug.show is
# lowered after ug.zb; with tier_order/extra/aa (ug.aa: uses Bx<u64>, no
# Show) it is lowered first.
#  1. Both builds succeed.
#  2. Every symbol the tier alone defines is defined, by the same name, with aa.
#  3. With aa, the only new names are aa's own and its instances (no second
#     name for a pre-existing instance).
#  CONTROL, measured: with the deferred hosting disabled (defer_host forced
#  false in lower_impl_block) check 2 is red: Bx<i64>::show and Bx<u8>::show
#  lose their `ug.zb$$Bx$..$G1$<T>__show__..` names when aa is added.
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
REPO="${3:?repo root}"
WORK="${4:?work dir}"
fail() { echo "FAIL: $*"; exit 1; }
rm -rf "$WORK" && mkdir -p "$WORK/tmp" || fail "cannot make $WORK"
export TMPDIR="$WORK/tmp"
SRC="$REPO/tests/logos/tier_order"

defs() { nm --defined-only "$1" 2>/dev/null | awk '$2 ~ /^[TWtw]$/ {print $3}' | sort -u; }
build() {   # build <name> <extra-dir>...
    local d="$WORK/$1"; shift
    mkdir -p "$d" && cp -r "$SRC/tier/." "$d/" || fail "copy $d"
    for x in "$@"; do cp -r "$SRC/extra/$x" "$d/" || fail "copy $x"; done
    printf 'module ug\nid ug_tier_order\nversion 0.1\nroot %s/\n' "$d" > "$d/ug.module"
    "$LOGOSC" -O2 --emit-module "$d/ug.module" -L "$LIBDIR" -o "$WORK/lib$(basename "$d").a" \
        > "$WORK/$(basename "$d").log" 2>&1 || { tail -5 "$WORK/$(basename "$d").log"; fail "building $(basename "$d")"; }
    defs "$WORK/lib$(basename "$d").a" > "$WORK/$(basename "$d").defs"
}
build alone
build with_aa aa

n=$(wc -l < "$WORK/alone.defs")
grep -q 'zb\$\$Bx\$.*\$G1\$u8__show__' "$WORK/alone.defs" \
    || fail "control: the tier alone defines no Bx<u8>::show instance named by the struct instance ($n symbols)"

missing=$(comm -23 "$WORK/alone.defs" "$WORK/with_aa.defs")
[ -z "$missing" ] || { echo "$missing"; fail "symbols of the tier renamed or dropped when ug.aa was added"; }

extra=$(comm -13 "$WORK/alone.defs" "$WORK/with_aa.defs" | grep -v 'ug\.aa\$\|__Cn\$\|\$G1\$u64__get__')
[ -z "$extra" ] || { echo "$extra"; fail "ug.aa added names that are not its own"; }
echo "ok: $n symbols of the tier unchanged with an unrelated module added"
