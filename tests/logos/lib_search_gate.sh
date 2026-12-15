#!/usr/bin/env bash
# lib_search_gate — a -L directory is a search path, never a population (ADR 0046 R4).
#
#   lib_search_gate.sh <logosc> <lib-dir> <repo> <work-dir>
#
# THE DEFECT. `--emit-module hi.module -L build/tests/logos` read every lib*.a in
# the directory (about 20 unrelated archives) and walked it recursively for
# `.logos` files (13,049 opens of generated test sources): 0.72 s against 0.31 s
# with a directory holding only its two dependencies. A parallel build failed
# once because libhi.a read an unrelated archive another rule was still writing.
#
# WHAT IS ASSERTED. The three_layer fixture (low <- mid <- hi, manifest
# `depends`) is built into a clean directory C, and again with a directory J
# that holds the same liblow.a/libmid.a plus junk: a valid unrelated archive, a
# corrupt one (a flipped byte), a truncated one (half-written), and a subdir of
# `.logos` sources that claim the fixture's own packages with a syntax error.
#  1. CONTROL. Each junk item bites when read: the corrupt and truncated archives
#     are refused when named with -l, and a junk source is a syntax error when
#     compiled.
#  2. libhi.a built with -L J is byte-identical to the one built with -L C.
#  3. strace: that build opens no file of J except liblow.a and libmid.a.
#  4. The same for a program (three_layer_chain) given -l J/libhi.a -L J: its
#     object equals the one compiled against C, and it opens from J only
#     libhi.a and the two archives libhi.a's import table names.
#  5. --extern (R5): libhi.a built with `--extern mid=C/libmid.a --extern low=…`
#     and a -L directory whose libmid.a is corrupt is identical, and that file is
#     not opened. A `depends` found nowhere is refused naming it and the paths
#     searched; an --extern whose archive is another module is refused.
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
REPO="${3:?repo}"
WORK="$(realpath -m "${4:?work dir}")"
fail() { echo "FAIL: $*"; exit 1; }
command -v strace > /dev/null || fail "strace not installed"
rm -rf "$WORK" && mkdir -p "$WORK/c" "$WORK/j/src/deep" "$WORK/out" "$WORK/tmp" || fail "cannot make $WORK"
export TMPDIR="$WORK/tmp"
C="$WORK/c" J="$WORK/j"
TL=tests/logos/three_layer

emit() {  # <manifest> <out> <log> <-L dir>
    ( cd "$REPO" && "$LOGOSC" --emit-module "$TL/$1.module" -L "$4" -L "$LIBDIR" -o "$2" ) > "$3" 2>&1
}
emit low "$C/liblow.a" "$WORK/low.log" "$C" || { tail -5 "$WORK/low.log"; fail "building liblow.a"; }
emit mid "$C/libmid.a" "$WORK/mid.log" "$C" || { tail -5 "$WORK/mid.log"; fail "building libmid.a"; }
# At the path the junk-directory build writes too: a module's id depends on its output path.
emit hi "$WORK/out/libhi.a" "$WORK/hi_c.log" "$C" || { tail -5 "$WORK/hi_c.log"; fail "building libhi.a in C"; }
mv "$WORK/out/libhi.a" "$C/libhi.a"

# The junk directory.
cp "$C/liblow.a" "$C/libmid.a" "$J/"
cp "$C/liblow.a" "$J/libunrelated.a"
cp "$C/libmid.a" "$J/libcorrupt.a"
# One flipped byte in the middle of the `.pkgi` member, read when an archive is indexed.
python3 -I -c '
import sys
f = open(sys.argv[1], "r+b"); a = f.read(); pos = 8
while pos + 60 <= len(a):
    name = a[pos:pos + 16].decode().rstrip(); sz = int(a[pos + 48:pos + 58])
    if name.rstrip("/").endswith(".pkgi"):
        o = pos + 60 + sz // 2; f.seek(o); f.write(bytes([a[o] ^ 0x5a])); sys.exit(0)
    pos += 60 + sz + (sz & 1)
sys.exit("no .pkgi member")' "$J/libcorrupt.a" || fail "cannot corrupt libcorrupt.a"
size=$(stat -c %s "$C/libmid.a")
head -c $((size / 3)) "$C/libmid.a" > "$J/libhalf.a"
for f in "$J/src/low.logos" "$J/src/deep/mid.logos"; do
    printf 'package three_layer.%s;\npub fn low_double(x: i32) -> i32 { return x * ; }\n' \
        "$(basename "$f" .logos)" > "$f"
done

# 1. CONTROL
for a in libcorrupt.a libhalf.a; do
    "$LOGOSC" -c "$REPO/tests/logos/pass/three_layer_chain.logos" -l "$J/$a" -o "$WORK/tmp/x.o" \
        > "$WORK/ctl_$a.log" 2>&1 && fail "control: $a named with -l was accepted"
    grep -q "invalid metadata\|truncated\|not framed" "$WORK/ctl_$a.log" \
        || { cat "$WORK/ctl_$a.log"; fail "control: $a refused without the metadata error"; }
done
"$LOGOSC" -c "$J/src/low.logos" -o "$WORK/tmp/x.o" > "$WORK/ctl_src.log" 2>&1 \
    && fail "control: the junk source compiles"
echo "control: the corrupt and truncated archives and the junk source are each refused when named"

# 2. + 3. --emit-module
( cd "$REPO" && strace -f -qq -e trace=open,openat -o "$WORK/hi_j.trace" \
    "$LOGOSC" --emit-module "$TL/hi.module" -L "$J" -L "$LIBDIR" -o "$WORK/out/libhi.a" ) > "$WORK/hi_j.log" 2>&1 \
    || { tail -5 "$WORK/hi_j.log"; fail "libhi.a with the junk directory"; }
cmp -s "$C/libhi.a" "$WORK/out/libhi.a" || fail "libhi.a differs with the junk directory"
opened() { grep -v ENOENT "$1" | grep -o "\"$J/[^\"]*\"" | tr -d '"' | sort -u; }
got=$(opened "$WORK/hi_j.trace" | tr '\n' ' ')
[ "$got" = "$J/liblow.a $J/libmid.a " ] || fail "--emit-module opened from the -L directory: $got"
echo "emit-module: libhi.a identical; from the -L directory it opened only $got"

# 4. a program
cp "$C/libhi.a" "$J/"
"$LOGOSC" -c "$REPO/tests/logos/pass/three_layer_chain.logos" -l "$C/libhi.a" -L "$C" -o "$WORK/prog_c.o" \
    > "$WORK/prog_c.log" 2>&1 || { tail -5 "$WORK/prog_c.log"; fail "program against C"; }
strace -f -qq -e trace=open,openat -o "$WORK/prog_j.trace" \
    "$LOGOSC" -c "$REPO/tests/logos/pass/three_layer_chain.logos" -l "$J/libhi.a" -L "$J" -o "$WORK/prog_j.o" \
    > "$WORK/prog_j.log" 2>&1 || { tail -5 "$WORK/prog_j.log"; fail "program against J"; }
cmp -s "$WORK/prog_c.o" "$WORK/prog_j.o" || fail "the program's object differs with the junk directory"
got=$(opened "$WORK/prog_j.trace" | tr '\n' ' ')
[ "$got" = "$J/libhi.a $J/liblow.a $J/libmid.a " ] || fail "the program opened from the -L directory: $got"
echo "program: object identical; from the -L directory it opened only $got"

# 5. --extern (R5): a named archive is opened from its path, never searched for.
mkdir -p "$WORK/k" "$WORK/empty"
cp "$J/libcorrupt.a" "$WORK/k/libmid.a"
( cd "$REPO" && strace -f -qq -e trace=open,openat -o "$WORK/hi_x.trace" \
    "$LOGOSC" --emit-module "$TL/hi.module" -L "$WORK/k" -L "$LIBDIR" \
    --extern mid="$C/libmid.a" --extern low="$C/liblow.a" -o "$WORK/out/libhi.a" ) > "$WORK/hi_x.log" 2>&1 \
    || { tail -5 "$WORK/hi_x.log"; fail "libhi.a with --extern"; }
cmp -s "$C/libhi.a" "$WORK/out/libhi.a" || fail "libhi.a differs when its dependencies are named with --extern"
n=$(grep -v ENOENT "$WORK/hi_x.trace" | grep -c "\"$WORK/k/")
[ "$n" = 0 ] || fail "--extern mid= still opened the -L directory's libmid.a"
echo "extern: libhi.a identical; the corrupt libmid.a in the -L directory was not opened"
( cd "$REPO" && "$LOGOSC" --emit-module "$TL/hi.module" -L "$WORK/empty" --no-system -o "$WORK/tmp/x.a" ) \
    > "$WORK/missing.log" 2>&1 && fail "a missing dependency was accepted"
grep -q "can't find library for \`mid\`.*$WORK/empty" "$WORK/missing.log" \
    || { cat "$WORK/missing.log"; fail "a missing dependency is not named with the paths searched"; }
"$LOGOSC" -c "$REPO/tests/logos/pass/three_layer_chain.logos" --extern mid="$C/liblow.a" -o "$WORK/tmp/x.o" \
    > "$WORK/misnamed.log" 2>&1 && fail "--extern mid= naming module low was accepted"
grep -q "the archive is module \`low\`" "$WORK/misnamed.log" \
    || { cat "$WORK/misnamed.log"; fail "--extern with the wrong module is refused without saying so"; }
echo "extern: a missing dependency and a misnamed --extern are refused, naming them"
echo "OK"
