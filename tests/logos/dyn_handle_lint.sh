#!/usr/bin/env bash
# dyn_handle_lint.sh REPO_ROOT
#
# ADR 0047 D1/D5: ONE HANDLE QUERY. "Is this an owning handle, a borrowed
# object, a raw pointer, the unsized pointee, a smart pointer around dyn?" is
# answered by `TypeRef::handle_kind()` (include/logos/compiler/sema.hpp, defined
# in src/compiler/sema.cpp) and nowhere else. The census (tests/dyn_exhaustive/
# CENSUS.md, Q1-Q6) found about 75 private answers that disagreed (D1-D20).
#
# Counted in the compiler sources outside those two files, each a RED hit:
#   1. a call of a deleted bit accessor (`owning_trait_object`,
#      `trait_owning_kind`, `mut_borrowed_trait_object`) -- a revert;
#   2. `Kind::TraitObject` and `const_val` on one line -- an inline bit test;
#   3. `struct_name()` compared with "Box" / "Rc" / "Arc" -- a smart pointer
#      recognised by spelling (D5: the lang items owned_box / rc / arc only;
#      a user struct named Box is not a box).
# The pin is 0. A planted canary proves each pattern can fire.
set -u
ROOT="${1:-.}"
SRC="$ROOT/src/compiler"
[ -d "$SRC" ] || { echo "FAIL(2): no $SRC"; exit 2; }

P1='\b(owning_trait_object|trait_owning_kind|mut_borrowed_trait_object)\('
P2='Kind::TraitObject.*const_val|const_val.*Kind::TraitObject'
P3='struct_name\(\)\)? *== *"(Box|Rc|Arc)"|\b[a-z_]+ *== *"(Box|Rc|Arc)" *\|\| *[a-z_]+ *== *"(Box|Rc|Arc)"'

# Canary: each pattern must match its planted line, or the lint measures nothing.
echo 'x.owning_trait_object()' | grep -qE "$P1" || { echo "FAIL(2): canary 1 did not fire"; exit 2; }
echo 'if (t.kind() == Kind::TraitObject && t.const_val())' | grep -qE "$P2" || { echo "FAIL(2): canary 2 did not fire"; exit 2; }
echo 't.struct_name() == "Box"' | grep -qE "$P3" || { echo "FAIL(2): canary 3 did not fire"; exit 2; }

hits=$(python3 - "$ROOT" "$P1" "$P2" "$P3" <<'PY'
import os, re, sys
root, pats = sys.argv[1], [re.compile(p) for p in sys.argv[2:]]
skip = {os.path.join(root, "include/logos/compiler/sema.hpp"), os.path.join(root, "src/compiler/sema.cpp")}
for base in ("src/compiler", "include/logos/compiler"):
    for d, _, fs in os.walk(os.path.join(root, base)):
        if "/probes" in d:
            continue
        for f in sorted(fs):
            path = os.path.join(d, f)
            if not f.endswith((".cpp", ".hpp", ".inc", ".h")) or path in skip:
                continue
            for i, line in enumerate(open(path, errors="replace"), 1):
                code = line.split("//", 1)[0]
                if any(p.search(code) for p in pats):
                    print(f"{os.path.relpath(path, root)}:{i}:{line.rstrip()}")
PY
)
n=$(printf '%s' "$hits" | grep -c . || true)
if [ "$n" -ne 0 ]; then
    echo "RED: $n inline trait-object handle test(s) outside sema.hpp / sema.cpp (pin 0). Ask TypeRef::handle_kind():"
    printf '%s\n' "$hits"
    exit 1
fi
echo "OK: 0 inline trait-object handle tests outside sema.hpp / sema.cpp."
