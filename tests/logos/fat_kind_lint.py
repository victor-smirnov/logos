#!/usr/bin/env python3
"""fat_kind_lint.py REPO_ROOT — ADR 0055 R0: the per-pointer-kind special cases may only fall.

ADR 0055 replaces the pointer kinds that carry their pointee (`Slice`, `TraitObject`,
`DstRef`, an `OwningKind` bit) with one pointer over any pointee, one `pointee_meta`,
one Box ADT, one `builtin_deref`, one `unsize`, and drop / probe / operators by impl.
Until then every special case is a line in src/compiler or include/logos/compiler that
asks one of the properties below. Each property's count of code lines (comments
stripped) is pinned in PINS; a count above its pin is RED (a new special case: answer
it through the row's mechanism instead). A count below its pin is reported; the row
that lowered it lowers its pin in the same commit. ADR 0055 R8: every pin is 0.

A line asking two properties counts once in each. A planted canary per property
proves each pattern can fire.
"""
import os, re, sys  # noqa: E401

# `LogosType::Kind`, or a bare `Kind` / a local alias of it (`K`, `K2`, `RK_`, `PK_`) not qualified
# by another type (`RawTerm::Kind::Str` is the datalog parser's).
KIND = r"(?:\bLogosType::Kind|(?<!::)\b(?:Kind|[A-Z]*K\d*_?))"
PROPS = {
    # "is it an owning (Box) form of an unsized pointee": the bit on a pointer kind (M3)
    "owning": (r"\b(owning_slice|slice_owning_kind|owning_dst|dst_owning_kind|owning_object|owning_kind|"
               r"OwningKind|OwnBox|is_owning_fat)\b", "x.owning_slice()"),
    # a pointer kind that carries its pointee (M1)
    "fat_kind": (KIND + r"::(Slice|TraitObject|DstRef|UnsizedSlice|UnsizedDyn)\b", "k == K::DstRef"),
    # a constructor of a pointer kind that carries its pointee (M1)
    "fat_ctor": (r"\bmake_(slice_type|trait_object|dst_ref|unsized_slice_type|raw_fat|unsized_dyn_type)\b",
                 "make_dst_ref(p, m)"),
    # the raw / mutable bits on a fat kind (M1)
    "fat_bits": (r"\b(raw_fat|RAW_FAT_BIT|DYN_MUT_BORROW_BIT|is_fat_mutref)\b", "t.raw_fat()"),
    # Box recognised by a private predicate, not one `is_box` (M3)
    "box_pred": (r"\b(is_stdlib_box|is_std_box|stdlib_smart_ptr_kind)\b|\"owned_box\"", "is_stdlib_box(t)"),
    # str split back out of Slice (M1, M6)
    "str_split": (KIND + r"::Str\b|\b(is_str_type|is_str_slice|bytes_slice_pair_)\b", "is_str_type(t)"),
    # the DST question answered privately, not by `pointee_meta` (M2)
    "dst_pred": (r"\b(is_effective_dst|is_dst|dyn_tail_dst_|inst_is_dst_|dst_tail_is_dyn_|struct_is_unsized|is_dst_tail_)\b",
                 "is_effective_dst(t)"),
    # per-pointee-class copies of deref, drop, unsize, impl identity and probe (M3-M6)
    "per_class": (r"\b(gen_drop_owning_slice|gen_drop_owning_dyn_handle|gen_drop_owning_dst|"
                  r"gen_drop_box_after_deref_move|let_init_is_owned_dyn_tail|owned_dst_place_|"
                  r"is_builtin_box_deref|borrow_owning_dyn_|reborrow_box_slice_recv_|reborrow_dst_place_|"
                  r"box_obj_borrow_|try_dst_unsize_coerce_|unsize_payload_to_hint_|struct_unsize_shape_ok|"
                  r"box_dyn_impl_target_|lookup_owning_dyn|type_str_owning_|object_form_slot|"
                  r"try_method_on_slice|try_method_on_dyn|dst_place_of_fat_ref_)\b|\$boxdyn\$", "borrow_owning_dyn_(e)"),
}
# Measured on ADR 0055 R0 (main 79f6448d3), then raised once by R0's slice-comparison arm (owning +2,
# fat_bits +2, str_split +1: a stop-the-bleed arm that R7 deletes). Only ever lowered after that.
# R2a (Box never collapses): owning 309 -> 182, fat_kind 867 -> 836, fat_ctor 92 -> 82, fat_bits 162 -> 158,
# box_pred 71 -> 5, per_class 82 -> 65; dst_pred 59 -> 61 RAISED: a partial move out of a `Box<S<dyn Tr>>`
# (gen_drop_box_after_deref_move asks dst_tail_is_dyn_) and a closure capturing its unsized tail (the BIR
# capture source asks is_dst_tail_) — the Box ADT's `*b` of a custom DST, which R3's pointee_meta answers.
# R1 (D2 pointee_meta): dst_pred 61 -> 0 (the seven predicates and the `is_dst` flag are one law, layout::pointee_meta,
# over each engine's struct_tail_; BIR's is_dst_tail_ folded into dst_place_), fat_kind 836 -> 829.
# R3 (D4 builtin_deref, `*b` a place): owning 182 -> 115 (the borrow / move / place readers of a bit no type
# carries since R2a), fat_kind 829 -> 816, fat_bits 158 -> 152, per_class 65 -> 53, then + 5 = 58 by COUNTING
# `dst_place_of_fat_ref_` (its definition and its 4 consumers: BIR loans, capture path, capture rewrite, move
# path): the `*&*b -> *b` re-spelling of an unsized Box place under a custom-DST projection, four private
# unwraps before, one helper now; R5a (D1: the projection takes the place) deletes it.
# R2b (D6 drop: drop_in_place by the pointee's metadata, Box's Drop only frees): owning 115 -> 95, fat_kind
# 816 -> 795, fat_bits 152 -> 150, per_class 58 -> 33 (gen_drop_owning_slice / _dyn_handle / _dst,
# gen_drop_box_after_deref_move, let_init_is_owned_dyn_tail, owned_dst_place_ and their callers deleted).
# ADR 0059 R1a (one copy of the canonical slice / reference / builtin-type builders in sema.hpp, which sema,
# mono's obligation env and the metaprog host build through): fat_ctor 82 -> 81.
# ADR 0059 R2 (the #ty TypeH -> type-tree builder and the &str value antiquote; ADR 0055 R4 deletes them with the kinds):
# fat_kind 795 -> 796: mp_fat_pointee_ (main.cpp; R1a's ref_pointee query now asks it too, its own arm deleted).
# fat_bits 150 -> 151: mp_type_tree_ (main.cpp; `*const [T]` vs `&[T]`).
# str_split 95 -> 97: mp_type_tree_ (main.cpp; bare `str`) and SemaChecker::antiquote_value_tag_ (sema_impl.hpp; a &str value).
# ADR 0059 TypeH str kind (reflection answers `str` as TYPE_KIND_STR, `[T]`'s element as T; ADR 0055 R5b deletes both
# with Str-as-element): fat_kind 796 -> 798, str_split 97 -> 98: reflected_kind (sema.hpp, the one kind every metaprog
# producer reflects) and the `[T]` arm of the array_elem query (main.cpp).
PINS = {
# str_split 98 -> 99 (ADR 0060 R6 S1): is_doc_str_leaf (sema.hpp), the type document's `str` leaf, over reflected_kind:
# `str` and its internal Str unit (`&str`'s element) document as one leaf; before, the unit was a sized `str` doc with str's uid.
# str_split 99 -> 85 (ADR 0059 R5 hook channel): the three rule-IR hook signature checks (deem item,
# mapping item, retired deem!) were five-to-seven is_str_type lines each; one is_rule_ir_hook_sig_ (sema_expr.cpp) now.
# ADR 0055 R4a (CoerceUnsized impls read structurally): per_class 33 -> 23 (struct_unsize_shape_ok's
# field-kind arms; the user-struct admit keeps its own until R4p), fat_kind 792 -> 796 (unsize_shape_ and the
# pre-D1 built-in pointer case of coerce_unsized_any_, deleted with the kinds by R5; unsize_changed_arg's pointer
# argument). Lowered to the measured counts: fat_kind 798 and str_split 85 had not followed earlier falls (792, 77).
# Then fat_kind 796 -> 799, fat_ctor 81 -> 83, fat_bits 151 -> 152: fat_ref_pointee_ (sema_expr.cpp), the one pointee query of a pre-D1
# `&dyn Tr` / `&[T]` / `&S<dyn>` that Pin's generic Deref target needs (`Pin<&mut dyn Tr>`: rcvgen
# rcv_tsz_pinm_dyn_sv_gfn, the object candidate); probe_method_'s DstRef step reads it too. R5 deletes it with the kinds.
# ADR 0055 R4b (one unsize entry unsize_coerce_): per_class 23 -> 18 (coerce_dyn_upcast, coerce_arg_to_dyn,
# try_dst_unsize_coerce_ deleted; coerce_unsized_any_ reads every pre-D1 pointer form by fat_pointee_any_).
# R4b step 3 (the enum payload's three unsize arms one unsize_payload_to_hint_): fat_kind 799 -> 798.
# (an inherited default's Self is the header type for every unnamed target, not a kind list): fat_kind 798 -> 797.
# (A2 relocation, squeue const_value_relocation_refused): fat_kind 797 -> 798, fat_bits 152 -> 153:
# SemaChecker::frozen_ptr_words_ (sema.cpp), the `&[T]` / `&str` word of a frozen const value — its arm (a shared,
# non-raw slice reference is relocated; `&str` by str_element_, an owning one refused by needs_drop). R5 folds it
# into the reference arm (one pointer, the pointee's Len metadata).
# fat_kind 798 -> 799 (a computed const's `&dyn Tr` relocates): frozen_ptr_words_'s `K::TraitObject` arm
# (sema.cpp); its owning / mutable / raw question is the one handle query (handle_kind). R5 deletes it with the kinds.
# fat_bits 153 -> 152 (mono subst_type of a slice keeps the rest of the type: c9fd0c901 rebuilds it from
# the type, not by re-asking its raw / fat bits; b240101b5's reborrow asks is_fat_mutref once).
# ADR 0055 R5a (Kind::DstRef retired: a custom-DST pointer is Ref/MutRef/Ptr of its struct):
# owning 95 -> 77, fat_kind 799 -> 665, fat_ctor 83 -> 67, fat_bits 152 -> 111.
# ADR 0055 R5b step 1 (`*const [T]` / `*mut [T]` / `*const str` are Ptr of `[T]` / `str`: no raw
# Slice is made, its readers and the dead owning-slice ones deleted): owning 77 -> 75, fat_bits 111 -> 107.
# ADR 0055 R5b step 2 (`&[T]` / `&mut [T]` are Ref / MutRef of `[T]`, Kind::Slice retired; `&str` and
# the byte-element question asked by one is_str_ref / is_byte_elem): owning 75 -> 33, fat_kind 665 -> 478,
# fat_ctor 67 -> 59, fat_bits 107 -> 68, str_split 77 -> 68.
# ADR 0055 R5b step 3 (`str` is its own pointee Kind::Str, not `[Str]`; "a pointee whose metadata
# is a length" asked by one is_len_pointee, the `str`-is-not-`[T]` guards deleted): fat_kind 478 -> 437,
# fat_ctor 59 -> 43, str_split 68 -> 62.
# ADR 0055 R5c step 1 (`*const dyn Tr` / `*mut dyn Tr` are Ptr of `dyn Tr`: RAW_FAT_BIT and raw_fat()
# deleted, the raw TraitObject readers with them): fat_kind 437 -> 428, fat_ctor 43 -> 41, fat_bits 68 -> 10.
# ADR 0055 R5c step 2 (`&dyn Tr` / `&mut dyn Tr` are Ref / MutRef of `dyn Tr`: Kind::TraitObject
# retired, OwningKind's borrow readers and DYN_MUT_BORROW_BIT with it): owning 33 -> 7, fat_kind 428 -> 250,
# fat_ctor 41 -> 28, fat_bits 10 -> 3, box_pred 5 -> 4, per_class 18 -> 13.
# (ADR 0061 R1: obligation.cpp asks `!Sized` at a closed type by one unsized_type): fat_kind 250 -> 249.
    "owning": 7, "fat_kind": 249, "fat_ctor": 28, "fat_bits": 3, "box_pred": 4, "str_split": 62, "dst_pred": 0, "per_class": 13,
}
BASES = ("src/compiler", "include/logos/compiler")
EXTS = (".cpp", ".hpp", ".inc", ".h")


def code_of(line, in_block):
    """The code part of one line: `//` comments and `/* */` blocks removed (string-naive, as the other lints)."""
    out, i = [], 0
    while i < len(line):
        if in_block:
            j = line.find("*/", i)
            if j < 0:
                return "".join(out), True
            i, in_block = j + 2, False
        else:
            j, k = line.find("//", i), line.find("/*", i)
            if j >= 0 and (k < 0 or j < k):
                out.append(line[i:j])
                return "".join(out), False
            if k >= 0:
                out.append(line[i:k])
                i, in_block = k + 2, True
            else:
                out.append(line[i:])
                return "".join(out), False
    return "".join(out), in_block


def count(root):
    pats = {p: re.compile(rx) for p, (rx, _) in PROPS.items()}
    hits = {p: [] for p in PROPS}
    for base in BASES:
        for d, _, fs in os.walk(os.path.join(root, base)):
            if "/probes" in d:
                continue
            for f in sorted(fs):
                if not f.endswith(EXTS):
                    continue
                path, blk = os.path.join(d, f), False
                for i, line in enumerate(open(path, errors="replace"), 1):
                    code, blk = code_of(line, blk)
                    for p, rx in pats.items():
                        if rx.search(code):
                            hits[p].append(f"{os.path.relpath(path, root)}:{i}")
    return hits


def main():
    root = sys.argv[1] if len(sys.argv) > 1 else "."
    if not os.path.isdir(os.path.join(root, "src/compiler")):
        print(f"FAIL(2): no {root}/src/compiler")
        return 2
    for p, (rx, canary) in PROPS.items():
        if not re.search(rx, code_of(canary, False)[0]) or re.search(rx, code_of("// " + canary, False)[0]):
            print(f"FAIL(2): canary of {p} did not fire (or fired in a comment)")
            return 2
    hits = count(root)
    red, fell = [], []
    for p in PROPS:
        n, pin = len(hits[p]), PINS[p]
        print(f"{p:10s} {n:5d}  (pin {pin})")
        if n > pin:
            red.append((p, n, pin))
        elif n < pin:
            fell.append((p, n, pin))
    total = sum(len(v) for v in hits.values())
    print(f"{'total':10s} {total:5d}  (pin {sum(PINS.values())})")
    for p, n, pin in fell:
        print(f"FELL: {p} {pin} -> {n}: lower its pin in tests/logos/fat_kind_lint.py in this commit")
    if red:
        for p, n, pin in red:
            print(f"RED: {p} rose {pin} -> {n}. A new per-pointer-kind special case; ADR 0055 answers it by its "
                  f"mechanism (one pointer, pointee_meta, Box ADT, builtin_deref, unsize, impls). Lines:")
            print("  " + "\n  ".join(hits[p]))
        return 1
    print("OK: no special-case count rose above its pin (ADR 0055).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
