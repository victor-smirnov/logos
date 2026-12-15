#!/usr/bin/env bash
# Archive integrity: no package may vanish from a module archive silently.
#
# Regression for the "silent package drop" class. Three properties:
#
#   1. SIZE IS NOT A LIMIT. A single source file far past the size at which a
#      package was once believed to drop (~3600 lines) still publishes its
#      package, and the package is usable by a consumer. The reported threshold
#      never existed; this test keeps it that way.
#
#   2. NO STALE MEMBERS. `ar r` inserts, it never truncates. Rebuilding an
#      archive whose module was renamed used to leave the previous build's
#      whole `<oldname>.{o,wr0,pkgi,imp}` quartet in place, so the loader saw
#      TWO .pkgi members and could index the STALE package set first-wins —
#      shipping dead code with exit 0. The archive must be exactly the members
#      the writer wrote.
#
#   3. THE WRITER VERIFIES ITSELF. emit_module reads the finished .a back
#      through the consumer's own reader and fails loudly, naming the package,
#      if anything it meant to publish did not arrive.
#
#   5. AN LFORGE ARCHIVE IS CHECKED. lforge assembles a library with `ar` over
#      `--only-file` outputs; it now seals it with `logosc --seal-archive`, so
#      the archive carries the `.symx` and `.dig` (LDIG3) members `--emit-module`
#      writes, and one flipped byte is refused where a consumer reads it
#      (ADR 0046 R0c). Before, such an archive had no record and was unchecked.
#
#   4. DOCUMENTATION IS NOT A LIMIT. scan_package_decl used to give up after 200
#      RAW lines, charging comments and blanks against that budget — so a module
#      whose header comment ran long simply had no package name, dropped out of
#      the index, and every consumer failed with "cannot find package" against a
#      build that exited 0. This is the bug property 1 was mistakenly written to
#      describe: the observation "three more comment lines and the package
#      disappears" was literally true, and it was misread as an archive SIZE
#      threshold because the experiment that refuted "size" used a file whose
#      `package` sat on line 1. The budget now counts SIGNIFICANT lines.
#
# Args: $1 = logosc path, $2 = LOGOS_LIB_DIR, $3 = lforge path

set -euo pipefail

LOGOSC="${1:?logosc path}"
LIB="${2:?LOGOS_LIB_DIR}"
LFORGE="${3:?lforge path}"

PROJ=$(mktemp -d)
trap 'rm -rf "$PROJ"' EXIT

# ── 1. A module far past the claimed size threshold ────────────────────────
# ~6000 lines / ~150KB in one file: comfortably past the ~3600 lines at which
# the package was reported to disappear.
mkdir -p "$PROJ/src"
cat > "$PROJ/big.module" <<EOF
module bigmod
version 0.1
root $PROJ/src/
EOF

{
    echo "package bigmod.grow;"
    echo
    for i in $(seq 0 999); do
        echo "pub fn grow_${i}(x: i64) -> i64 {"
        echo "    let a: i64 = x + ${i};"
        echo "    let b: i64 = a * 3;"
        echo "    return b - ${i};"
        echo "}"
    done
} > "$PROJ/src/grow.logos"

LINES=$(wc -l < "$PROJ/src/grow.logos")
[ "$LINES" -gt 5000 ] || { echo "FAIL: fixture only $LINES lines, want >5000"; exit 1; }

"$LOGOSC" --emit-module "$PROJ/big.module" -L "$LIB" -o "$PROJ/libbig.a" >/dev/null 2>&1

# The package must be advertised in the .pkgi the loader consults.
# ⚠ NOT `… | grep -q`. Under `set -o pipefail` grep exits at its first match and
# closes the pipe; `ar`/`strings` take SIGPIPE 141 and pipefail reports the
# MATCH as a failed pipeline. Read the index out ONCE, then match the file.
ar p "$PROJ/libbig.a" bigmod.pkgi 2>/dev/null | strings > "$PROJ/bigmod.idx"
grep -qx "bigmod.grow" "$PROJ/bigmod.idx" || {
    echo "FAIL: bigmod.grow ($LINES lines) missing from libbig.a package index"
    ar t "$PROJ/libbig.a"
    exit 1
}

# ── …and it is actually USABLE, not merely listed ──────────────────────────
cat > "$PROJ/use.logos" <<'EOF'
package use_bigmod;
use bigmod.grow;
fn main() -> i32 {
    return grow_999(0) as i32;
}
EOF

"$LOGOSC" "$PROJ/use.logos" -l "$PROJ/libbig.a" -o "$PROJ/use.o" >/dev/null 2>&1
cc "$PROJ/use.o" "$PROJ/libbig.a" "$LIB"/lib*.a -lpthread -lm -o "$PROJ/use" 2>/dev/null
"$PROJ/use" && rc=$? || rc=$?
# grow_999(0) = ((0 + 999) * 3) - 999 = 1998; 1998 mod 256 = 206.
[ "$rc" = "206" ] || { echo "FAIL: consumer returned $rc, want 206"; exit 1; }

# ── 2. Rebuild under a new module name leaves no stale members ─────────────
cat > "$PROJ/big.module" <<EOF
module bigmod2
version 0.1
root $PROJ/src/
EOF
cat > "$PROJ/src/grow.logos" <<'EOF'
package bigmod2.grow;
pub fn only_fn(x: i64) -> i64 {
    return x + 1;
}
EOF

"$LOGOSC" --emit-module "$PROJ/big.module" -L "$LIB" -o "$PROJ/libbig.a" >/dev/null 2>&1

# ⚠ THE `if` FORM IS THE DANGEROUS ONE: a SIGPIPE'd pipeline reads as FALSE, so
# a stale member that IS present would read as absent and this gate would pass
# on exactly the thing it forbids.
ar t "$PROJ/libbig.a" > "$PROJ/members.txt"
if grep -q '^bigmod\.' "$PROJ/members.txt"; then
    echo "FAIL: stale members from the previous build survived the rebuild"
    ar t "$PROJ/libbig.a"
    exit 1
fi
NPKGI=$(ar t "$PROJ/libbig.a" | grep -c '\.pkgi$')
[ "$NPKGI" = "1" ] || { echo "FAIL: $NPKGI .pkgi members in archive, want 1"; exit 1; }

# The stale package must no longer be advertised by this archive.
# ⚠ Same inverted form: a match reported as a miss is this gate going green on
# a stale package that is still advertised.
ar p "$PROJ/libbig.a" bigmod2.pkgi 2>/dev/null | strings > "$PROJ/bigmod2.idx"
if grep -qx "bigmod.grow" "$PROJ/bigmod2.idx"; then
    echo "FAIL: stale package bigmod.grow still advertised after rebuild"
    exit 1
fi

# ── 4. A long header comment must not hide the package declaration ─────────
# 400 comment lines before `package` — twice the old 200-raw-line budget.
cat > "$PROJ/doc.module" <<EOF
module docmod
version 0.1
root $PROJ/docsrc/
EOF
mkdir -p "$PROJ/docsrc"
{
    for i in $(seq 0 399); do
        echo "// header line ${i}: modules are allowed to be documented."
    done
    echo
    echo "package docmod.documented;"
    echo "pub fn answer() -> i64 {"
    echo "    return 42;"
    echo "}"
} > "$PROJ/docsrc/documented.logos"

HDR=$(grep -n "^package" "$PROJ/docsrc/documented.logos" | cut -d: -f1)
[ "$HDR" -gt 200 ] || { echo "FAIL: fixture puts package on line $HDR, want >200"; exit 1; }

"$LOGOSC" --emit-module "$PROJ/doc.module" -L "$LIB" -o "$PROJ/libdoc.a" >/dev/null 2>&1

ar p "$PROJ/libdoc.a" docmod.pkgi 2>/dev/null | strings > "$PROJ/docmod.idx"
grep -qx "docmod.documented" "$PROJ/docmod.idx" || {
    echo "FAIL: docmod.documented (package on line $HDR) missing from package index"
    ar t "$PROJ/libdoc.a"
    exit 1
}

cat > "$PROJ/usedoc.logos" <<'EOF'
package use_docmod;
use docmod.documented;
fn main() -> i32 {
    return answer() as i32;
}
EOF

"$LOGOSC" "$PROJ/usedoc.logos" -l "$PROJ/libdoc.a" -o "$PROJ/usedoc.o" >/dev/null 2>&1
cc "$PROJ/usedoc.o" "$PROJ/libdoc.a" "$LIB"/lib*.a -lpthread -lm -o "$PROJ/usedoc" 2>/dev/null
"$PROJ/usedoc" && drc=$? || drc=$?
[ "$drc" = "42" ] || { echo "FAIL: documented-module consumer returned $drc, want 42"; exit 1; }

# ── 3. The writer's self-verification is wired and reports package counts ──
LOGOS_EMIT_VERBOSE=1 "$LOGOSC" --emit-module "$PROJ/big.module" -L "$LIB" \
    -o "$PROJ/libbig.a" >"$PROJ/verbose.log" 2>&1 || true
grep -q "verified .* published package" "$PROJ/verbose.log" || {
    echo "FAIL: emit_module did not verify published packages after ar"
    tail -20 "$PROJ/verbose.log"
    exit 1
}


# ── 5. An lforge archive carries the record `--emit-module` writes (ADR 0046 R0c) ──
# lforge assembles a library with `ar` over `--only-file` outputs; `logosc
# --seal-archive` then adds the `.symx` index and the `.dig` record, so a
# flipped byte in the archive is refused where a consumer reads it, as in an
# `--emit-module` archive (logos_09_archive_corrupt), not compiled.
LF="$PROJ/lf"
mkdir -p "$LF/src/core" "$LF/src/app"
cat > "$LF/lforge.writ" <<'EOF2'
{
name: "sealed", version: "0.1.0",
targets: [
    { kind: "lib", name: "core", src: "src/core" },
    { kind: "bin", name: "app", src: "src/app", entry: "main", deps: ["core"] }
]
}
EOF2
printf 'package core;\npub fn answer() -> i32 { return 42; }\n' > "$LF/src/core/core.logos"
printf 'package app;\nuse core;\nfn main() -> i32 { return answer(); }\n' > "$LF/src/app/main.logos"
(cd "$LF" && LOGOSC="$LOGOSC" LOGOS_LIB_DIR="$LIB" "$LFORGE" build) > "$PROJ/lf.log" 2>&1 || {
    echo "FAIL: lforge build failed"; cat "$PROJ/lf.log"; exit 1; }
"$LF/.lforge/debug/out/app" && arc=$? || arc=$?
[ "$arc" = "42" ] || { echo "FAIL: lforge app returned $arc, want 42"; exit 1; }
CORE="$LF/.lforge/debug/out/libcore.a"
ar t "$CORE" > "$PROJ/lf_members.txt"
# Readers find these members by suffix. Their name is the archive's one stem, as in the
# stdlib's: the `.wr0` member's whenever there is one `.wr0` (whole-module or per-file).
lf_members() {  # lf_members <tag>: the property over $CORE
for x in symx dig; do
    n=$(grep -c "\.$x\$" "$PROJ/lf_members.txt")
    [ "$n" = 1 ] || { echo "FAIL: $1: $CORE has $n .$x members, want 1"; cat "$PROJ/lf_members.txt"; exit 1; }
done
if [ "$(grep -c '\.wr0$' "$PROJ/lf_members.txt")" = 1 ]; then
    w=$(grep '\.wr0$' "$PROJ/lf_members.txt"); w=${w%.wr0}
    grep -qx "$w.symx" "$PROJ/lf_members.txt" && grep -qx "$w.dig" "$PROJ/lf_members.txt" ||
        { echo "FAIL: $1: $CORE: .symx/.dig do not share the .wr0 member's stem $w"; cat "$PROJ/lf_members.txt"; exit 1; }
fi
}
lf_members whole-module
(cd "$LF" && rm -rf .lforge && LOGOSC="$LOGOSC" LOGOS_LIB_DIR="$LIB" "$LFORGE" build --per-file) > "$PROJ/lfp.log" 2>&1 || {
    echo "FAIL: lforge --per-file build failed"; cat "$PROJ/lfp.log"; exit 1; }
ar t "$CORE" > "$PROJ/lf_members.txt"
lf_members per-file
(cd "$LF" && rm -rf .lforge && LOGOSC="$LOGOSC" LOGOS_LIB_DIR="$LIB" "$LFORGE" build) > "$PROJ/lf.log" 2>&1 || {
    echo "FAIL: lforge build failed"; cat "$PROJ/lf.log"; exit 1; }
# Control: the untouched archive compiles the consumer.
"$LOGOSC" "$LF/src/app/main.logos" --extern core="$CORE" -o "$PROJ/lf_ok.o" >"$PROJ/lf_ok.log" 2>&1 || {
    echo "FAIL: consumer of the sealed archive did not compile"; cat "$PROJ/lf_ok.log"; exit 1; }
# One flipped byte where the consumer provably reads, in two places; each is refused:
#  wr0-header  the `.wr0` member's Writ header, which every consumer reads (the `.wr0`
#              payload is checked where it is handed out);
#  pkgi        the middle of the `.pkgi` member: every member but `.wr0` is checked
#              whole (ar_walk), so this is the chunked check of ADR 0046 R0c on a chunk
#              that is read, whatever the layout.
# (One flip in the middle of the `.wr0` member was until ADR 0051 R4: in a whole-module
# `.wr0` that byte is a name this consumer never reads, so its chunk is never checked.)
for kind in wr0-header pkgi; do
python3 - "$CORE" "$PROJ/lf_bad.a" "$kind" <<'PY'
import struct, sys
a = bytearray(open(sys.argv[1], "rb").read()); pos, ln, hit = 8, b"", None
while pos + 60 <= len(a):
    h = a[pos:pos + 60]; name = h[:16].decode().rstrip(); sz = int(h[48:58])
    if name == "//": ln = bytes(a[pos + 60:pos + 60 + sz])
    elif name.startswith("/") and name[1:2].isdigit(): o = int(name[1:]); name = ln[o:ln.index(b"/", o)].decode()
    name = name.rstrip("/")
    if sys.argv[3] == "pkgi" and name.endswith(".pkgi"): hit = pos + 60 + sz // 2
    if sys.argv[3] == "wr0-header" and name.endswith(".wr0"):
        d = bytes(a[pos + 60:pos + 60 + sz])
        shoff, = struct.unpack_from("<Q", d, 0x28); shn, shstr = struct.unpack_from("<HH", d, 0x3c)
        sh = lambda i: struct.unpack_from("<IIQQQQ", d, shoff + 64 * i)
        so = sh(shstr)[4]
        for i in range(1, shn):
            n, _, _, _, off, _ = sh(i)
            if d[so + n:d.index(b"\0", so + n)] == b".lwrit": hit = pos + 60 + off + 2
    pos += 60 + sz + (sz & 1)
assert hit, "no place for " + sys.argv[3]
a[hit] ^= 0x5a
open(sys.argv[2], "wb").write(a)
PY
rm -f "$PROJ/lf_bad.o"
if "$LOGOSC" "$LF/src/app/main.logos" --extern core="$PROJ/lf_bad.a" -o "$PROJ/lf_bad.o" >"$PROJ/lf_bad.log" 2>&1; then
    echo "FAIL: $kind: a corrupt lforge archive was compiled against"; exit 1
fi
grep -q "error: found invalid metadata files: $PROJ/lf_bad.a" "$PROJ/lf_bad.log" || {
    echo "FAIL: $kind: the corrupt lforge archive was not refused as invalid metadata"; cat "$PROJ/lf_bad.log"; exit 1; }
! grep -q "internal compiler error" "$PROJ/lf_bad.log" || { echo "FAIL: $kind: ICE on a corrupt lforge archive"; exit 1; }
[ ! -e "$PROJ/lf_bad.o" ] || { echo "FAIL: $kind: an object was written against a corrupt archive"; exit 1; }
done

echo "OK"
