#!/usr/bin/env bash
# idl_cxx_gate.sh LOGOSC IDL_DIR INCLUDE_DIR LIB_DIR WRIT_LIB_DIR — ADR 0064 I4.
#
# The C++ backend end to end, in one process: for each IDL_DIR/idl_cxx_*.logos
# (an IDL file that is also the Logos server, `#![no_main]`, one C entry):
#   1. `logosc --emit-idl --cxx` (logos-idl's C++ backend over the description
#      document) writes the header; it must compile on its own (-Werror);
#   2. the client IDL_DIR/<name>_client.cpp, written against that header, is
#      linked with the server's object and run: each command built by a
#      generated view class, sent as a document image to the server, its reply
#      read back as the method's C++ result;
#   3. its output must equal IDL_DIR/<name>.expected, whose values are derived
#      by hand from the server's methods (the client notes the derivation).
set -u
LOGOSC=$1; IDL=$2; INC=$3; LIB=$4; WLIB=$5
CXX=${CXX:-c++}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
fail=0; n=0
shopt -s nullglob
ARCHIVES=("$LIB"/liblstdlib*.a "$LIB"/liblogos-*.a)
for src in "$IDL"/idl_cxx_*.logos; do
    name=$(basename "$src" .logos); n=$((n + 1))
    client="$IDL/${name}_client.cpp"; want="$IDL/$name.expected"
    for f in "$client" "$want"; do [ -f "$f" ] || { echo "FAIL $name: no $f"; fail=1; continue 2; }; done
    if ! "$LOGOSC" --emit-idl --cxx "$src" -o "$T/$name.hpp" > "$T/gen.log" 2>&1; then
        echo "FAIL $name: logos-idl --cxx failed:"; grep -v 'warning: ' "$T/gen.log" | head -10; fail=1; continue
    fi
    printf '#include "%s.hpp"\n' "$name" > "$T/alone.cpp"
    if ! "$CXX" -std=c++23 -Wall -Wextra -Werror -I "$INC" -I "$T" -fsyntax-only "$T/alone.cpp" > "$T/alone.log" 2>&1; then
        echo "FAIL $name: the generated header does not compile on its own:"; head -20 "$T/alone.log"; fail=1; continue
    fi
    if ! "$LOGOSC" "$src" -o "$T/server.o" > "$T/server.log" 2>&1; then
        echo "FAIL $name: the server does not compile:"; grep -v 'warning: ' "$T/server.log" | head -10; fail=1; continue
    fi
    if ! "$CXX" -std=c++23 -Wall -Wextra -Werror -I "$INC" -I "$T" -c "$client" -o "$T/client.o" > "$T/client.log" 2>&1; then
        echo "FAIL $name: the client does not compile against the header:"; head -20 "$T/client.log"; fail=1; continue
    fi
    if ! "$CXX" "$T/client.o" "$T/server.o" -Wl,--start-group "${ARCHIVES[@]}" -Wl,--end-group \
            -L "$WLIB" -llogos-writ -Wl,-rpath,"$WLIB" -lpthread -lm -luring \
            -Wl,--gc-sections -Wl,--allow-multiple-definition -o "$T/run" > "$T/link.log" 2>&1; then
        echo "FAIL $name: link failed:"; head -10 "$T/link.log"; fail=1; continue
    fi
    if ! "$T/run" > "$T/out" 2> "$T/err"; then
        echo "FAIL $name: the client exited non-zero:"; tail -5 "$T/out" "$T/err"; fail=1; continue
    fi
    if ! diff "$T/out" "$want" > "$T/diff"; then
        echo "FAIL $name: the round trips differ from $want:"; head -20 "$T/diff"; fail=1; continue
    fi
done
[ "$n" -gt 0 ] || { echo "FAIL: no $IDL/idl_cxx_*.logos"; exit 1; }
if [ $fail = 0 ]; then echo "idl_cxx: $n server(s), every command round-tripped from the generated C++ client"; exit 0; fi
exit 1
