#!/usr/bin/env bash
# module_groups_gate — a stdlib layer is a group of modules (ADR 0050 R1).
#
#   module_groups_gate.sh <logosc> <lib-dir> <repo> <work-dir>
#
# Fixtures under tests/logos/module_groups: mg-a and mg-b are members of group
# mem (mg-b `depends mg-a`), mg.group lists them, mg-hi is a member of group lcm,
# mg-low (group mem) depends on mg-hi, mg-user is a user module with `depends mg`.
#
# WHAT IS ASSERTED.
#  1. A member's archive stamps its group in `.pkgi` (`@group mem`).
#  2. `depends mg` sees every member: mg-user uses both mg.a and mg.b and builds,
#     with `--extern mg=<mg.group>` and with the group file and the members found
#     only in a -L dir. CONTROL: a group file listing only mg-a, and mg.b is not found.
#  3. A member that depends on a higher group's member is refused (D4).
#     CONTROL: the same module with `tier mem` in place of `group mem` builds.
#  4. A member that depends on an archive with no group is refused.
#  5. Two sibling members' copies of one upstream generic instance are weak and
#     link together (mg-c, like mg-b, instantiates mg-a's keep<i64>).
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
REPO="${3:?repo root}"
WORK="${4:?work dir}"
fail=0
bad() { printf 'FAIL: %s\n' "$*"; fail=1; }
rm -rf "$WORK" && mkdir -p "$WORK/tmp" "$WORK/dir" "$WORK/one" || { echo "FAIL: cannot make $WORK"; exit 1; }
WORK="$(cd "$WORK" && pwd)"
LIBDIR="$(cd "$LIBDIR" && pwd)"
REPO="$(cd "$REPO" && pwd)"
export TMPDIR="$WORK/tmp"
FX=tests/logos/module_groups

emit() {   # emit <manifest> <out.a> <log> [args...]
    local m="$1" o="$2" l="$3"; shift 3
    (cd "$REPO" && "$LOGOSC" --emit-module "$m" -L "$LIBDIR" "$@" -o "$o") > "$l" 2>&1
}

emit $FX/a/mg-a.module "$WORK/libmg-a.a" "$WORK/a.log" || { bad "mg-a does not build"; cat "$WORK/a.log"; }
emit $FX/b/mg-b.module "$WORK/libmg-b.a" "$WORK/b.log" --extern mg-a="$WORK/libmg-a.a" ||
    { bad "mg-b does not build"; cat "$WORK/b.log"; }

# 1. the stamp
(cd "$WORK" && ar t libmg-b.a) > "$WORK/b.members"
pk=$(grep -m1 '\.pkgi$' "$WORK/b.members")
(cd "$WORK" && ar p libmg-b.a "$pk") > "$WORK/b.pkgi"
grep -aqx '@group mem' "$WORK/b.pkgi" || bad "case 1: libmg-b.a's .pkgi has no '@group mem'"

# 2. a dependency on a group is a dependency on its members
emit $FX/user/mg-user.module "$WORK/libmg-user.a" "$WORK/user.log" --extern mg="$REPO/$FX/mg.group" \
    --extern mg-a="$WORK/libmg-a.a" --extern mg-b="$WORK/libmg-b.a" ||
    { bad "case 2: mg-user does not build with --extern mg=mg.group"; cat "$WORK/user.log"; }
cp "$REPO/$FX/mg.group" "$WORK/libmg-a.a" "$WORK/libmg-b.a" "$WORK/dir/"
emit $FX/user/mg-user.module "$WORK/libmg-user2.a" "$WORK/user2.log" -L "$WORK/dir" ||
    { bad "case 2: mg-user does not build with the group in a -L dir"; cat "$WORK/user2.log"; }
printf 'group mg\nmember mg-a\n' > "$WORK/one/mg.group"
if emit $FX/user/mg-user.module "$WORK/libmg-user3.a" "$WORK/user3.log" --extern mg="$WORK/one/mg.group" \
    --extern mg-a="$WORK/libmg-a.a"; then
    bad "case 2 control: a group file without mg-b still found mg.b"
fi

# 3. the layering check
emit $FX/hi/mg-hi.module "$WORK/libmg-hi.a" "$WORK/hi.log" || { bad "mg-hi does not build"; cat "$WORK/hi.log"; }
if emit $FX/low/mg-low.module "$WORK/libmg-low.a" "$WORK/low.log" --extern mg-hi="$WORK/libmg-hi.a"; then
    bad "case 3: a group mem member built against a group lcm member"
fi
grep -q 'error: `mg-low` (group mem) depends on `mg-hi` (group lcm)' "$WORK/low.log" ||
    { bad "case 3: no layering diagnostic"; cat "$WORK/low.log"; }
sed 's/^group mem$/tier mem/' "$REPO/$FX/low/mg-low.module" > "$WORK/mg-low-tier.module"
emit "$WORK/mg-low-tier.module" "$WORK/libmg-low-tier.a" "$WORK/lowt.log" --extern mg-hi="$WORK/libmg-hi.a" ||
    { bad "case 3 control: the same module as a non-member does not build"; cat "$WORK/lowt.log"; }

# 4. no group below a member
printf 'module mg-a2\nid mg_a2_fixture\nversion 0.1\nroot %s/\ngroup mem\nprelude logos.lang.prelude\ndepends logos-lang\ndepends mg-user\n' \
    "$FX/a" > "$WORK/mg-a2.module"
if emit "$WORK/mg-a2.module" "$WORK/libmg-a2.a" "$WORK/a2.log" --extern mg-user="$WORK/libmg-user.a" \
    --extern mg-a="$WORK/libmg-a.a" --extern mg-b="$WORK/libmg-b.a"; then
    bad "case 4: a member built against an archive with no group"
fi
grep -q 'depends on `mg-user` (no group)' "$WORK/a2.log" || { bad "case 4: no diagnostic"; cat "$WORK/a2.log"; }

# 5. Sibling members instantiate the same upstream generic: mg-b and mg-c both
#    define keep<i64> of mg-a, a mono instance, so it is weak (W), and the two
#    archives link together without --allow-multiple-definition.
#    CONTROL, measured: with instances emitted strong, `ld -r` reports a
#    multiple definition of the instance.
emit $FX/c/mg-c.module "$WORK/libmg-c.a" "$WORK/c.log" --extern mg-a="$WORK/libmg-a.a" ||
    { bad "mg-c does not build"; cat "$WORK/c.log"; }
for m in b c; do
    nm "$WORK/libmg-$m.a" 2>/dev/null > "$WORK/$m.nm"
    grep -E '^[0-9a-f]+ W .*keep' "$WORK/$m.nm" > "$WORK/$m.keep"
    [ -s "$WORK/$m.keep" ] || { bad "case 5: libmg-$m.a defines no weak keep instance"; grep keep "$WORK/$m.nm"; }
done
ld -r --whole-archive "$WORK/libmg-b.a" "$WORK/libmg-c.a" -o "$WORK/bc.o" > "$WORK/ld.log" 2>&1 ||
    { bad "case 5: the sibling archives do not link together"; cat "$WORK/ld.log"; }

if [ "$fail" != "0" ]; then echo "module_groups_gate: FAILED"; exit 1; fi
echo "module_groups_gate: OK (group stamp, group expansion, layering check, weak sibling instances)"
