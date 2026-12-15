#!/usr/bin/env bash
# abi_pub_visibility_gate.sh <logosc> <lib-dir>
#
# The `.abi-pub` archive member (the public-symbol allowlist `--emit-abi`
# scopes the spec by) lists Public items only (ADR 0054 D2): a `pub fn` and a
# `pub` method of a `pub struct` are in it; a `pub(crate)` / `pub(super)` /
# `pub(in ..)` / private fn, and the methods of a `pub(crate)` struct, are not.
# The `pub` items are the canary: a member that lists nothing fails too.
set -uo pipefail
LOGOSC=$(realpath "${1:?usage: abi_pub_visibility_gate.sh <logosc> <lib-dir>}")
LIBDIR=$(realpath "${2:?}")
WD=$(mktemp -d "${TMPDIR:-/tmp}/abi_pub_vis_XXXXXX")
trap 'rm -rf "$WD"' EXIT
mkdir -p "$WD/src/apv"
printf 'module apvmod\nversion 0.1\nroot src/\n' > "$WD/m.module"
cat > "$WD/src/apv/inner.logos" <<'EOF'
package apv.inner;
pub fn apv_pub_fn() -> i32 { return 1i32; }
pub(crate) fn apv_crate_fn() -> i32 { return 2i32; }
pub(super) fn apv_super_fn() -> i32 { return 3i32; }
pub(in apv) fn apv_in_fn() -> i32 { return 4i32; }
fn apv_priv_fn() -> i32 { return 5i32; }
pub struct ApvPub { pub v: i32 }
impl ApvPub { pub fn apv_pub_method(&self) -> i32 { return self.v; } }
pub(crate) struct ApvCrate { pub v: i32 }
impl ApvCrate { pub fn apv_crate_method(&self) -> i32 { return self.v; } }
pub fn apv_use_all() -> i32 {
    let c: ApvCrate = ApvCrate { v: 6i32 };
    return apv_crate_fn() + apv_super_fn() + apv_in_fn() + apv_priv_fn() + c.apv_crate_method();
}
EOF
( cd "$WD" && "$LOGOSC" --emit-module m.module -o libapv.a -L "$LIBDIR" ) > "$WD/emit.log" 2>&1 \
    || { tail -5 "$WD/emit.log"; echo "FAIL: --emit-module"; exit 1; }
( cd "$WD" && ar p libapv.a apvmod.abi-pub > pub.o ) 2>/dev/null \
    || { ar t "$WD/libapv.a"; echo "GATE BROKEN: no apvmod.abi-pub member"; exit 4; }
strings "$WD/pub.o" | tr ' ' '\n' > "$WD/pub.txt"
fail=0
for want in apv_pub_fn apv_pub_method apv_use_all; do
    grep -q "$want" "$WD/pub.txt" || { echo "FAIL: public '$want' missing from .abi-pub"; fail=1; }
done
for deny in apv_crate_fn apv_super_fn apv_in_fn apv_priv_fn apv_crate_method; do
    grep -q "$deny" "$WD/pub.txt" && { echo "FAIL: restricted '$deny' listed in .abi-pub"; fail=1; }
done
[ "$fail" -eq 0 ] || exit 1
echo "OK: .abi-pub lists the 3 public fns/methods and none of the 5 restricted ones"
exit 0
