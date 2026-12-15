#!/usr/bin/env bash
# archive_corrupt_gate — a corrupt archive is a clear user error (ADR 0046 R0c, as Rust's E0786).
#
#   archive_corrupt_gate.sh <logosc> <lib-dir> <repo> <work-dir>
#
# THE DEFECT. With the embedded stdlib gone (ADR 0045 R5m reverted), the archive
# file is the only source of metadata and nothing checked it: a flipped byte in a
# `.wr0` whose `.dig` was intact compiled to "lang item Option not defined", a
# truncated archive lost its last members silently, a misplaced Writ image was
# an ICE.
#
# WHAT IS ASSERTED. A copy of the stdlib directory; in each case one archive of
# the copy is damaged and the command that reads the damaged bytes is run:
#  0. CONTROL. The untouched copy compiles hw to the object the real directory
#     gives; every flipped offset below is inside the member it names.
#  1. One flipped byte in each checked member kind of liblogos-lang.a: the
#     `.wr0` header, a file's AST image, the LIR blob, the sema LIR, the exports
#     (read under LOGOS_TRACE_PHASES), `.pkgi`, `.imp`, `.symx`, `.dig`;
#     `.abi-layout`/`.abi-pub` under --emit-abi, `.abi-closure` under --abi-closure.
#  2. The archive truncated; its `.dig` removed; a `.dig` of the pre-R0c format
#     (32 bytes); the archive re-`ar`ed with a member in front, so its Writ
#     images are no longer 16-byte aligned (the shift is checked).
# Each must exit non-zero with "error: found invalid metadata files: <archive>"
# and "rebuild", no internal compiler error, and no output file.
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
REPO="${3:?repo}"
WORK="${4:?work dir}"
fail=0
bad() { printf 'FAIL: %s\n' "$*"; fail=1; }
rm -rf "$WORK" && mkdir -p "$WORK/tmp" || { echo "FAIL: cannot make $WORK"; exit 1; }
WORK="$(cd "$WORK" && pwd)"
LIBDIR="$(cd "$LIBDIR" && pwd)"
export TMPDIR="$WORK/tmp"
HW="$REPO/tests/scale/hw.logos"
LANG_A=liblogos-lang.a

# Prints "<kind> <offset>" for a byte in the middle of each region of an archive.
cat > "$WORK/regions.py" <<'EOF'
import struct, sys
a = open(sys.argv[1], "rb").read()
def members():
    pos, ln = 8, b""
    while pos + 60 <= len(a):
        h = a[pos:pos + 60]; name = h[:16].decode().rstrip(); sz = int(h[48:58])
        if name == "//": ln = a[pos + 60:pos + 60 + sz]
        elif name.startswith("/") and name[1:2].isdigit():
            o = int(name[1:]); name = ln[o:ln.index(b"/", o)].decode()
        else: name = name.rstrip("/")
        yield name, pos + 60, sz
        pos += 60 + sz + (sz & 1)
def payload(at, sz, sec):
    d = a[at:at + sz]
    shoff, = struct.unpack_from("<Q", d, 0x28); shn, shstr = struct.unpack_from("<HH", d, 0x3c)
    sh = lambda i: struct.unpack_from("<IIQQQQ", d, shoff + 64 * i)
    so = sh(shstr)[4]
    for i in range(1, shn):
        n, _, _, _, off, s = sh(i)
        if d[so + n:d.index(b"\0", so + n)].decode() == sec: return at + off, s
    sys.exit("no section " + sec)
mid = lambda lo, n: lo + n // 2
for name, at, sz in members():
    kind = name[name.rfind("."):]
    if kind == ".wr0":
        p, n = payload(at, sz, ".lwrit")
        print(".wr0-header", p + 2, p)
        q = p + 16; ver, nf = struct.unpack_from("<II", a, p + 8)
        pad = lambda q: q + 4 + struct.unpack_from("<I", a, q)[0]
        for _ in range(nf):
            l, = struct.unpack_from("<I", a, q); path = a[q + 4:q + 4 + l].decode(); q += 4 + l
            l, = struct.unpack_from("<I", a, q); q += 4 + l
            al, = struct.unpack_from("<Q", a, q); q = pad(q + 8)
            if path.endswith("/option.logos"): print(".wr0-ast", mid(q, al), q)
            q += al
        l, = struct.unpack_from("<Q", a, q); print(".wr0-exports", mid(q + 8, l), q + 8); q += 8 + l
        l, = struct.unpack_from("<Q", a, q); q = pad(q + 8); print(".wr0-lir", mid(q, l), q); q += l + 8
        l, = struct.unpack_from("<Q", a, q); q += 8 + l
        l, = struct.unpack_from("<Q", a, q); q = pad(q + 8); print(".wr0-semalir", mid(q, l), q)
    elif kind in (".pkgi", ".imp", ".symx", ".dig", ".abi-layout", ".abi-closure", ".abi-pub"):
        print(kind, mid(at, sz), at)
EOF
flip() {  # flip <file> <offset>
    python3 -I -c 'import sys; f=open(sys.argv[1],"r+b"); o=int(sys.argv[2]); f.seek(o); b=f.read(1); f.seek(o); f.write(bytes([b[0]^0x5a]))' "$1" "$2"
}
fresh() {  # a copy of the stdlib dir in $WORK/c; liblogos-lang.a is a real copy
    rm -rf "$WORK/c" && cp -al "$LIBDIR" "$WORK/c" && rm "$WORK/c/$LANG_A" && cp "$LIBDIR/$LANG_A" "$WORK/c/$LANG_A"
}
OUT="$WORK/out"
run() {  # run <mode>: rc in $rc, stderr+stdout in $WORK/run.log
    rm -f "$OUT"
    case "$1" in
        compile) LOGOS_LIB_DIR="$WORK/c" "$LOGOSC" -O2 -c "$HW" -o "$OUT" ;;
        trace) LOGOS_TRACE_PHASES=1 LOGOS_LIB_DIR="$WORK/c" "$LOGOSC" -O2 -c "$HW" -o "$OUT" ;;
        abi) LOGOS_LIB_DIR="$WORK/c" "$LOGOSC" --emit-abi -L "$WORK/c" -o "$OUT" ;;
        closure) LOGOS_LIB_DIR="$WORK/c" "$LOGOSC" --abi-closure -L "$WORK/c" ;;
    esac > "$WORK/run.log" 2>&1
    rc=$?
}
refused() {  # refused <case> <mode>
    run "$2"
    local log; log=$(cat "$WORK/run.log")
    if [ "$rc" = 0 ] || [[ "$log" != *"error: found invalid metadata files: $WORK/c/$LANG_A: "*"; rebuild"* ]] \
        || [[ "$log" == *"internal compiler error"* ]] || [ -e "$OUT" ]; then
        bad "$1: rc=$rc, expected the invalid-metadata error and no output"; tail -3 "$WORK/run.log"
    else
        echo "refused: $1: $(grep -o 'invalid metadata files: .*' "$WORK/run.log" | sed "s|$WORK/c/||g")"
    fi
}

# 0. CONTROL
"$LOGOSC" -O2 -c "$HW" -o "$WORK/real.o" > "$WORK/real.log" 2>&1 || { tail -3 "$WORK/real.log"; echo "FAIL: hw over $LIBDIR"; exit 1; }
fresh; run compile
[ "$rc" = 0 ] && cmp -s "$OUT" "$WORK/real.o" || bad "control: the untouched copy does not give the same hw object (rc=$rc)"
for m in abi closure; do run $m; grep -q "invalid metadata" "$WORK/run.log" && bad "control: $m over the untouched copy"; done
python3 -I "$WORK/regions.py" "$LIBDIR/$LANG_A" > "$WORK/regions.txt" || { echo "FAIL: regions"; exit 1; }
for k in .wr0-header .wr0-ast .wr0-exports .wr0-lir .wr0-semalir .pkgi .imp .symx .dig .abi-layout .abi-closure .abi-pub; do
    [ "$(grep -c "^$k " "$WORK/regions.txt")" = 1 ] || bad "control: no single $k region in $LANG_A"
done
[ "$fail" = 0 ] || exit 1
echo "control: the copy gives hw's object; 12 regions located"

# 1. ONE FLIPPED BYTE PER MEMBER KIND
while read -r kind off _; do
    case "$kind" in .wr0-exports) mode=trace ;; .abi-layout|.abi-pub) mode=abi ;; .abi-closure) mode=closure ;; *) mode=compile ;; esac
    fresh; flip "$WORK/c/$LANG_A" "$off"; refused "flipped byte in $kind" "$mode"
done < "$WORK/regions.txt"

# 2. TRUNCATED, NO .dig, OLD .dig, MISALIGNED
fresh; truncate -s $(( $(stat -c %s "$WORK/c/$LANG_A") * 2 / 3 )) "$WORK/c/$LANG_A"; refused truncated compile
fresh; ar d "$WORK/c/$LANG_A" logos-lang.dig && refused "no .dig" compile
fresh; ( cd "$WORK/tmp" && head -c 32 /dev/zero > logos-lang.dig.bin \
    && objcopy -I binary -O elf64-x86-64 --rename-section .data=.ldigest logos-lang.dig.bin logos-lang.dig \
    && ar r "$WORK/c/$LANG_A" logos-lang.dig ) && refused "pre-R0c .dig" compile
# `ar rcs` rewrites the symbol index too, so the shift is 60 + |a.txt| plus the
# index's change in size: a 6-byte front can land aligned by chance (it did when
# the stdlib's objects changed size). A front 2 bytes longer then cannot.
for front in 'front\n' 'front!!\n'; do
    fresh; mkdir -p "$WORK/x" && ( cd "$WORK/x" && rm -f ./* && ar x "$WORK/c/$LANG_A" && printf "$front" > a.txt \
        && rm "$WORK/c/$LANG_A" && ar rcs "$WORK/c/$LANG_A" a.txt $(ar t "$LIBDIR/$LANG_A") )
    python3 -I "$WORK/regions.py" "$WORK/c/$LANG_A" | awk '$1 == ".wr0-header" { exit ($3 % 16 == 0) }' && break
done
python3 -I "$WORK/regions.py" "$WORK/c/$LANG_A" | awk '$1 == ".wr0-header" { exit ($3 % 16 == 0) }' \
    || bad "control: the re-archived .wr0 payload is still 16-byte aligned"
refused misaligned compile

[ "$fail" = 0 ] && echo "PASS: every damaged archive refused" || exit 1
