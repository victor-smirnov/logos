#!/usr/bin/env bash
# metadata_digest_gate — the D4 digest covers the metadata, not the objects (ADR 0046 D4, ADR 0049 R3 P2).
#
#   metadata_digest_gate.sh <logosc> <lib-dir> <repo> <work-dir>
#
# A dependent compiles against a dependency's metadata (`.wr0`, `.pkgi`, `.imp`,
# `.symx`) and records its digest, as rustc records a crate's SVH. The digest used
# to cover the objects too, so a dependent's bytes depended on the dependency's
# codegen, and a dependent could not be compiled before that codegen finished.
# It also covered the `.wr0` placement pads, which move with the member's offset
# in the file, i.e. with the size of the objects in front of it.
#
# WHAT IS ASSERTED. dd-a (tests/logos/depdigest/a) is built at -O2 as 16 units
# and as 4 units:
#  1. CONTROL: the two archives' objects differ, and so do their `.wr0` members
#     (the pads moved); their `.symx` members are identical.
#  2. Their D4 digests (in `.dig`) are equal.
#  3. dd-b built against each is byte-identical.
# A digest that still covered the objects or the pads fails 2 and 3.
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
REPO="${3:?repo root}"
WORK="${4:?work dir}"
fail=0
bad() { printf 'FAIL: %s\n' "$*"; fail=1; }
rm -rf "$WORK" && mkdir -p "$WORK/tmp" "$WORK/lib" || { echo "FAIL: cannot make $WORK"; exit 1; }
WORK="$(cd "$WORK" && pwd)"
LIBDIR="$(cd "$LIBDIR" && pwd)"
REPO="$(cd "$REPO" && pwd)"
case "$LOGOSC" in /*) ;; *) LOGOSC="$(cd "$(dirname "$LOGOSC")" && pwd)/$(basename "$LOGOSC")" ;; esac
export TMPDIR="$WORK/tmp"
LIB="$WORK/lib"   # archives only: a -L directory is also searched for sources

# member <archive> <suffix>: sha256 of the member whose name ends with suffix (one line per member);
# digest <archive>: the D4 digest in its `.dig` record (after the LDIG3 magic).
cat > "$WORK/ar.py" <<'EOF'
import hashlib, struct, sys
a = open(sys.argv[2], "rb").read()
pos, ln, ms = 8, b"", []
while pos + 60 <= len(a):
    h = a[pos:pos + 60]; name = h[:16].decode().rstrip(); sz = int(h[48:58]); body = a[pos + 60:pos + 60 + sz]
    if name == "//": ln = body
    elif name.startswith("/") and name[1:2].isdigit():
        o = int(name[1:]); name = ln[o:ln.index(b"/", o)].decode()
    ms.append((name.rstrip("/"), body)); pos += 60 + sz + (sz & 1)
if sys.argv[1] == "member":
    for n, b in ms:
        if n.endswith(sys.argv[3]): print(n, hashlib.sha256(b).hexdigest())
else:
    m = struct.pack("<Q", 0x334749444c)
    for n, b in ms:
        if n.endswith(".dig"): i = b.find(m); print(b[i + 8:i + 40].hex() if i >= 0 else "none")
EOF
ar_py() { python3 -I "$WORK/ar.py" "$@"; }

emit() {  # emit a|b <units> <copy-to>
    ( cd "$REPO" && LOGOS_EMIT_SHARDS="$2" "$LOGOSC" -O2 --emit-module "tests/logos/depdigest/$1/dd-$1.module" \
        -L "$LIBDIR" -L "$LIB" -o "$LIB/libdd-$1.a" ) > "$WORK/emit_$1_$2.log" 2>&1 \
        || { bad "emit $1 at $2 units failed"; tail -5 "$WORK/emit_$1_$2.log"; return 1; }
    cp "$LIB/libdd-$1.a" "$3"
}

emit a 16 "$WORK/a16.a" && emit b 16 "$WORK/b16.a" &&
emit a 4 "$WORK/a4.a" && emit b 16 "$WORK/b4.a" || { echo "metadata_digest_gate: FAILED"; exit 1; }

[ "$(ar_py member "$WORK/a16.a" .o)" != "$(ar_py member "$WORK/a4.a" .o)" ] || bad "control: the objects do not differ"
[ "$(ar_py member "$WORK/a16.a" .wr0)" != "$(ar_py member "$WORK/a4.a" .wr0)" ] ||
    bad "control: the .wr0 members do not differ (the pads did not move; the pad case is vacuous)"
[ "$(ar_py member "$WORK/a16.a" .symx)" = "$(ar_py member "$WORK/a4.a" .symx)" ] || bad "control: the .symx members differ"
d16=$(ar_py digest "$WORK/a16.a"); d4=$(ar_py digest "$WORK/a4.a")
[ "${#d16}" = 64 ] || bad "no digest in a16.a ($d16)"
[ "$d16" = "$d4" ] || bad "the digest depends on the objects or the pads: $d16 vs $d4"
cmp -s "$WORK/b16.a" "$WORK/b4.a" || bad "dd-b built against the 16-unit and the 4-unit dd-a differ"

if [ "$fail" != "0" ]; then echo "metadata_digest_gate: FAILED"; exit 1; fi
echo "metadata_digest_gate: OK (digest $d16 of dd-a at 16 and 4 units; dd-b byte-identical)"
