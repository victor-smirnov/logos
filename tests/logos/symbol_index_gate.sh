#!/usr/bin/env bash
# symbol_index_gate — `.symx` holds the exported symbols, fixed before codegen (ADR 0049 R3, P1).
#
#   symbol_index_gate.sh <lib-dir> <work-dir>
#
# A dependent compile asks a dependency "do you define X?" (skeleton-skip, mono's
# reuse of an instance, define-or-declare in mlir_gen). Before P1 the answer came
# from the armap, which exists only after LLVM. Now `.symx` carries the names the
# module defines as lowered, before any optimisation; emit_module refuses an
# archive whose objects disagree (settle_exports). This gate checks the relation
# on the stdlib layers the corpus links against:
#  1. every `.symx` name is a global the armap names;
#  2. every armap name missing from `.symx` is a hidden local ThinLTO promoted
#     (`<name>.llvm.<digits>`), a name a lower layer's `.symx` holds, or a weak
#     object (`V`, a linkonce constant each user re-emits);
#  3. each module's `.symx` is non-empty, and the modules' together hold >= 1000
#     names (the relation is not vacuous; lcm-rt alone exports a few dozen).
set -uo pipefail

LIBDIR="${1:?stdlib bin dir}"
WORK="${2:?work dir}"
fail=0
bad() { printf 'FAIL: %s\n' "$*"; fail=1; }
rm -rf "$WORK" && mkdir -p "$WORK" || { echo "FAIL: cannot make $WORK"; exit 1; }
LIBDIR="$(cd "$LIBDIR" && pwd)"

# The names in an archive's `.symx` (LSYMX2: header, slots, then the names).
cat > "$WORK/symx.py" <<'EOF'
import struct, sys
a = open(sys.argv[1], "rb").read()
pos, ln = 8, b""
while pos + 60 <= len(a):
    h = a[pos:pos + 60]; name = h[:16].decode().rstrip(); sz = int(h[48:58]); body = a[pos + 60:pos + 60 + sz]
    if name == "//": ln = body
    elif name.startswith("/") and name[1:2].isdigit():
        o = int(name[1:]); name = ln[o:ln.index(b"/", o)].decode()
    if name.rstrip("/").endswith(".symx"):
        shoff, = struct.unpack_from("<Q", body, 0x28); shn, = struct.unpack_from("<H", body, 0x3c)
        for i in range(1, shn):
            _, ty, _, _, off, s = struct.unpack_from("<IIQQQQ", body, shoff + 64 * i)
            if ty == 1 and s:
                d = body[off:off + s]
                magic, nslots, n, nsz = struct.unpack_from("<QQQQ", d, 0)
                assert magic == 0x32584d59534c, "not LSYMX2"
                names = d[32 + 8 * nslots:32 + 8 * nslots + nsz].split(b"\0")[:-1]
                assert len(names) == n
                sys.stdout.write("".join(x.decode() + "\n" for x in names))
    pos += 60 + sz + (sz & 1)
EOF

lower=""; total=0
. "$(dirname "$0")/../../scripts/stdlib_modules.sh"   # ADR 0050: the stdlib modules, lowest first
for L in $(stdlib_modules "$(dirname "$0")/../.."); do
    A="$LIBDIR/liblogos-$L.a"
    python3 -I "$WORK/symx.py" "$A" | LC_ALL=C sort -u > "$WORK/$L.symx" || { bad "$L: cannot read .symx"; continue; }
    nm -g --defined-only "$A" 2>/dev/null | sed -nE 's/^[0-9a-fA-F]+ (.) (.*)$/\1\t\2/p' > "$WORK/$L.nm"
    cut -f2 "$WORK/$L.nm" | LC_ALL=C sort -u > "$WORK/$L.armap"
    n=$(grep -c '' "$WORK/$L.symx")
    [ "$n" -ge 1 ] || bad "$L: .symx holds no names"
    total=$((total + n))
    LC_ALL=C comm -23 "$WORK/$L.symx" "$WORK/$L.armap" > "$WORK/$L.only_symx"
    [ -s "$WORK/$L.only_symx" ] && bad "$L: $(grep -c '' "$WORK/$L.only_symx") .symx name(s) the objects do not define, e.g. $(head -n 1 "$WORK/$L.only_symx")"
    awk -F'\t' '$1=="V"{print $2}' "$WORK/$L.nm" | LC_ALL=C sort -u > "$WORK/$L.weakobj"
    cat $lower "$WORK/$L.weakobj" /dev/null | LC_ALL=C sort -u > "$WORK/$L.allowed"
    LC_ALL=C comm -13 "$WORK/$L.symx" "$WORK/$L.armap" | grep -Ev '\.llvm\.[0-9]+$' \
        | LC_ALL=C comm -23 - "$WORK/$L.allowed" > "$WORK/$L.only_armap"
    [ -s "$WORK/$L.only_armap" ] && bad "$L: $(grep -c '' "$WORK/$L.only_armap") armap name(s) missing from .symx, e.g. $(head -n 1 "$WORK/$L.only_armap")"
    echo "$L: .symx $n names"
    lower="$lower $WORK/$L.symx"
done

[ "$total" -ge 1000 ] || bad "the modules' .symx hold $total names together, expected >= 1000"
if [ "$fail" != "0" ]; then echo "symbol_index_gate: FAILED"; exit 1; fi
echo "symbol_index_gate: OK (.symx = the exported symbols of each layer)"
