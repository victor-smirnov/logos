#!/usr/bin/env bash
# pipeline_gate — a pipelined stdlib build is the non-pipelined one, byte for byte (ADR 0049 R3).
#
#   pipeline_gate.sh <logosc> <lib-dir> <meta-dir> <repo> <work-dir>
#
# The build compiles each stdlib layer against its dependencies' METADATA archives
# (<meta-dir>: .wr0 .pkgi .imp .symx .abi-* and -O0 JIT objects, written before the
# dependency's codegen), not against their final archives. What could differ: the
# dependent reads a metadata archive (its own pads, its own objects), and its
# metaprograms run the dependency's -O0 JIT objects instead of its -O2 objects.
#
# WHAT IS ASSERTED.
#  1. Each layer rebuilt NOT pipelined, against the final archives of <lib-dir>
#     (the old build), is byte-identical to the layer in <lib-dir>.
#  2. Each metadata archive agrees with its final archive: the same `.pkgi`,
#     `.imp`, `.symx` and `.abi-*` members, the same `.wr0` once its placement pads
#     are removed, the same D4 digest, and >= 1 object (its JIT objects).
#  3. Every fixture module under tests/logos that depends on the stdlib only,
#     built against <meta-dir> first, is byte-identical to the same module built
#     against <lib-dir>: its metaprograms give the same output on the -O0 JIT
#     objects as on the -O2 ones.
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
META="${3:?stdlib metadata dir}"
REPO="${4:?repo root}"
WORK="${5:?work dir}"
fail=0
bad() { printf 'FAIL: %s\n' "$*"; fail=1; }
rm -rf "$WORK" && mkdir -p "$WORK/tmp" "$WORK/np" || { echo "FAIL: cannot make $WORK"; exit 1; }
WORK="$(cd "$WORK" && pwd)"
LIBDIR="$(cd "$LIBDIR" && pwd)"
META="$(cd "$META" && pwd)"
REPO="$(cd "$REPO" && pwd)"
case "$LOGOSC" in /*) ;; *) LOGOSC="$(cd "$(dirname "$LOGOSC")" && pwd)/$(basename "$LOGOSC")" ;; esac
export TMPDIR="$WORK/tmp"

# 1. The layers, not pipelined. -o names the build's own path (the module id does
#    not depend on it: the stdlib manifests carry `id`), then the archive moves.
. "$REPO/scripts/stdlib_modules.sh"
MODS=$(stdlib_modules "$REPO")
for L in $MODS; do
    mapfile -t ext < <(stdlib_externs "$REPO" "$L" "$LIBDIR")
    ( cd "$REPO" && LOGOS_LIB_DIR="$LIBDIR" "$LOGOSC" -O2 --emit-module "$(stdlib_manifest "$REPO" "$L")" "${ext[@]}" \
        -o "$WORK/np/liblogos-$L.a" ) > "$WORK/np_$L.log" 2>&1 || { bad "1: $L does not build"; tail -5 "$WORK/np_$L.log"; continue; }
    cmp -s "$WORK/np/liblogos-$L.a" "$LIBDIR/liblogos-$L.a" ||
        bad "1: liblogos-$L.a built against the final archives differs from the pipelined build's"
done

# 2. Each metadata archive against its final archive.
cat > "$WORK/agree.py" <<'EOF'
import hashlib, struct, sys
def members(path):
    a = open(path, "rb").read(); pos, ln, out = 8, b"", {}
    while pos + 60 <= len(a):
        h = a[pos:pos + 60]; name = h[:16].decode().rstrip(); sz = int(h[48:58]); body = a[pos + 60:pos + 60 + sz]
        if name == "//": ln = body
        elif name.startswith("/") and name[1:2].isdigit():
            o = int(name[1:]); name = ln[o:ln.index(b"/", o)].decode()
        out.setdefault(name.rstrip("/"), body); pos += 60 + sz + (sz & 1)
    return out
def section(b):
    shoff, = struct.unpack_from("<Q", b, 0x28); shn, = struct.unpack_from("<H", b, 0x3c)
    for i in range(1, shn):
        _, ty, _, _, off, s = struct.unpack_from("<IIQQQQ", b, shoff + 64 * i)
        if ty == 1 and s: return b[off:off + s]
    return b""
def unpadded(d):   # write_writ0's format: drop each u32 pad count and its zero bytes
    p, out = 16, [d[:16]]
    n, = struct.unpack_from("<I", d, 12)
    def take(k):
        nonlocal p; out.append(d[p:p + k]); p += k
    def pad():
        nonlocal p; k, = struct.unpack_from("<I", d, p); p += 4 + k
    for _ in range(n):
        l, = struct.unpack_from("<I", d, p); take(4 + l)
        l, = struct.unpack_from("<I", d, p); take(4 + l)
        l, = struct.unpack_from("<Q", d, p); take(8); pad(); take(l)
    l, = struct.unpack_from("<Q", d, p); take(8 + l)
    l, = struct.unpack_from("<Q", d, p); take(8); pad(); take(l)
    if p < len(d): take(8)
    if p < len(d):
        l, = struct.unpack_from("<Q", d, p); take(8 + l)
        l, = struct.unpack_from("<Q", d, p); take(8); pad(); take(l)
    assert p == len(d), "trailing bytes"
    return b"".join(out)
def digest(ms):
    m = struct.pack("<Q", 0x334749444c)
    for n, b in ms.items():
        if n.endswith(".dig"): i = b.find(m); return b[i + 8:i + 40]
meta, final = members(sys.argv[1]), members(sys.argv[2])
bad = []
for n, b in final.items():
    if n.endswith((".pkgi", ".imp", ".symx", ".abi-layout", ".abi-closure", ".abi-pub")) and meta.get(n) != b: bad.append(n)
    if n.endswith(".wr0") and (n not in meta or unpadded(section(meta[n])) != unpadded(section(b))): bad.append(n)
if digest(meta) is None or digest(meta) != digest(final): bad.append("D4 digest")
if not any(n.endswith(".o") for n in meta): bad.append("no JIT object")
print(" ".join(bad))
EOF
for L in $MODS; do
    r=$(python3 -I "$WORK/agree.py" "$META/liblogos-$L.a" "$LIBDIR/liblogos-$L.a" 2>&1) || r="unreadable: $r"
    [ -z "$r" ] || bad "2: the metadata archive of $L disagrees with its final archive: $r"
done

# 3. The stdlib-only fixture modules, against the metadata archives and against the final ones.
mods=()
while IFS= read -r m; do
    if awk '$1=="depends" && $2 !~ /^logos-(lang|mem|lcm|std)$/ {x=1} END {exit x}' "$REPO/$m"; then mods+=("$m"); fi
done < <(cd "$REPO" && find tests/logos -name '*.module' | LC_ALL=C sort)
[ "${#mods[@]}" -ge 20 ] || bad "3: ${#mods[@]} fixture modules, expected >= 20"
one() {   # one <manifest> <tag> <lib-dir>: one -o path for both tags (a module id may derive from it)
    local out="$WORK/fx/$(basename "$1" .module).a"
    mkdir -p "$WORK/fx" "$WORK/tmp/$2/$(basename "$1")"
    ( cd "$REPO" && TMPDIR="$WORK/tmp/$2/$(basename "$1")" LOGOS_LIB_DIR="$LIBDIR" \
        "$LOGOSC" --emit-module "$1" -L "$3" -o "$out" ) > "$out.$2.log" 2>&1
    echo $? > "$out.$2.rc"
    mv -f "$out" "$out.$2" 2>/dev/null
}
for m in "${mods[@]}"; do one "$m" final "$LIBDIR" & done; wait
for m in "${mods[@]}"; do one "$m" meta "$META" & done; wait
n=0
for m in "${mods[@]}"; do
    out="$WORK/fx/$(basename "$m" .module).a"
    rf=$(cat "$out.final.rc"); rt=$(cat "$out.meta.rc")
    [ "$rf" = "$rt" ] || { bad "3: $m exits $rf against the final archives, $rt against the metadata"; tail -3 "$out.meta.log"; continue; }
    if [ "$rf" != 0 ]; then   # a fixture that must be refused: refused alike
        sed "s|$META|LIB|g" "$out.meta.log" | cmp -s - <(sed "s|$LIBDIR|LIB|g" "$out.final.log") ||
            bad "3: $m is refused differently against the metadata archives"
        n=$((n + 1)); continue
    fi
    cmp -s "$out.final" "$out.meta" || bad "3: $m built against the metadata archives differs"
    n=$((n + 1))
done

if [ "$fail" != "0" ]; then echo "pipeline_gate: FAILED"; exit 1; fi
echo "pipeline_gate: OK (4 layers byte-identical unpipelined; 4 metadata archives agree; $n fixture modules identical)"
