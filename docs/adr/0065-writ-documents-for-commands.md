# ADR 0065. Writ documents v2: schemas for commands

Status: PROPOSED; W1, W2 implemented; W3, W4, W5. Row order set by User («оформляй ADR 0065 в этом порядке»); more than 52 fields is out of scope for now («больше 52 полей не надо, пока что»). The layer under ADR 0064 D2: commands and results are native documents.

## Problem

ADR 0064 makes a command a Writ document of a schema and a result a document of a schema. ADR 0011 schemas were built for TOM-only (branch `feat/writ-schemas`, merged as `ccfd62251`), and the work stopped after the merge. Today a schema has:

- field codes 0..51 (the wire keys), scalar and `&str` fields, user field types through `WritField` (stdlib/lang/writ/wmap.logos);
- generic schemas (`T: WritField`), `schema enum` with `match`, methods and traits on schemas;
- field read and write sugar, `make::<S>()`, `view::<S>()` (trusted), `view_checked::<S>() -> Option<S>`.

A command document needs what it lacks:

| Need | Today |
|---|---|
| A view tied to the document it reads | The view is `{m, z}` with no region; nothing stops it outliving its `Writ` |
| Optional fields | An absent field reads as the type's zero; no `Option<T>` field |
| Default values | None; `= N` is the field code |
| A nested schema as a field | Only `WRef<S>` in stdlib/mem/core/writ/el_ir.logos (mem layer), no pass/ test |
| Arrays and maps of schema values, `bytes` | None; the only escape is the untyped `WAny` field |
| A document literal checked against its schema | `@{…}` never consults a schema and cannot produce a schema's TOM; a document is built by `make` and one field write at a time |
| Fields of an associated type (`C::Key`) | Untested |
| Evolution | No check; a peer's schema is trusted |

Deferred items elsewhere that this layer closes: WQL D4 (0012-writ-query-language: optionality only through `Option`-typed schema fields, STRICT), schema-typed parameters (0012-impl-seam §11, item 6).

## Precedent

- **Cap'n Proto (Rust)**: `foo::Reader<'a>` and `foo::Builder<'a>` borrow the message; a reader cannot outlive it. Defaults are not stored: an absent field reads as the declared default. Evolution: add fields with new ordinals, never reuse or retype one.
- **FlatBuffers (Rust)**: `Table<'a>` borrows the buffer; `Vector<'a, T>` for arrays of tables.
- **protobuf 3**: `optional` gives presence; defaults are not on the wire.
- **serde**: a missing field is an error unless it is `Option` or `#[serde(default)]`.
- **Rust struct literals**: a missing field is E0063, an unknown one E0560.

## Decision

### W1. A view borrows its document

- A schema view carries the region of the `Writ` it reads: `S<'w>`, as Cap'n Proto's `Reader<'a>`. `wr.view::<S>()`, `view_checked` and `make` return a view tied to the borrow of `wr` by ordinary elision. `Writ` is interior-mutable, so writes go through the same shared borrow.
- A field of a borrowed type (`&'w str`, W3's views) carries `'w`.
- `S` written without a region in a signature elides as any Rust lifetime parameter does.
- This comes first: a command document passed across a call, a channel or a pipeline step (ADR 0064 D3, D7) must not outlive its buffer.

**As built.**

- The view's TOM field is `m: &'w WMap<Wu6, WAny>`, the document borrowed for `'w`. The stdlib handle is `WSchemaH<'w>`, and `Writ::make_schema_h<'w>(&'w self, …) -> WSchemaH<'w>`.
- A field read is `<F as WritField<'w>>::from_field(p.m, KEY)`. `trait WritField<'w> { fn from_field(m: &'w WMap<Wu6, WAny>, key: u8) -> Self; fn to_wany(self, z) -> WAny; }`, and `impl<'w> WritField<'w> for &'w str`, so a `&str` read through `S<'w>` lives exactly as long as the document (Cap'n Proto's `FromPointerReader<'a>`).
- Rust's rules follow from the lifetime parameter, unchanged:
  - `impl S` is E0726: write `impl S<'_>`, and `self: Self` instead of `self: S`;
  - a function with no input to elide from must name the region (E0106);
  - a struct field must name it (`struct H<'w> { p: Person<'w> }`).
- Methods on a view that return data of the document take `self` by value; the view is a Copy handle. With `&self`, elision ties the result to the borrow of the local view instead of to `'w`.
- **Before W1 (measured).** The BIR checker's hidden region of the old `{*const WMap, *mut u8}` view already held the `Writ` loan on the view value itself: returning, dropping or moving the `Writ` under a live view was refused. The holes were the values read through it:
  - a `&str` field read outlived the `Writ` (fail/schema_str_field_outlives_writ_fail);
  - the `Writ` could be dropped under a live read (fail/schema_str_field_writ_dropped_fail).
  - Control: reverting the `&'w str` impl to an unbounded `&'a str` admits both again.
- **WAny.** `WAny` is `#[borrow_carrying]`: it carries a hidden, unnameable region. So `WRef<S<'w>>::any()` passes `'w` into the `WAny`, and a `WAny` stored into a `'d` structure ties the view to `'d`. WQL builds its IR from such handles and stores them into `'d` structures (`CRule<'d>`). So its signatures name the region:
  - about 40 functions take `S<'d>` or `h: &'d Writ`;
  - 4 structs take a region parameter.
- **Residual (W1b).** A view bound from a `WAny` (`w.view::<S>()`) still has an unbounded region: the `WAny`'s region has no name, so no signature can transfer it (rustc E0106 for `fn(WAny) -> S<'_>`). Closing it needs `WAny<'w>`, a nameable region on the erased handle. That is a separate row, because `WAny` is used throughout stdlib.

**W1b as built.**

- **`WAny<'w>` names the hidden region.** A `#[borrow_carrying]` type that declares no lifetime carries one region, and one written lifetime argument names it. `WAny` stays an enum with no declared parameter, so a bare `WAny` keeps its meaning everywhere: a region the borrow checker infers from the body.
  - `fn as_p<'w>(a: WAny<'w>) -> P<'w>` passes the region on, and `fn get<'w>(h: &'w Writ, o: &Writ) -> WAny<'w>` ties the result to `h` alone (pass/schema_view_wany_region).
  - **Measured before deciding.** A strict Rust `enum WAny<'w>` (E0106 on every bare `WAny` in a field, E0726 on every `impl WAny`) failed the stdlib's first module with 54 errors: the 52 stdlib ADTs with a `WAny` field and their users would all have needed a region. Naming the region one already carries closes the hole without that cascade. Region-generic structs write it where it is the struct's region: WQL's `CClause<'d>` has `head: WAny<'d>`, so a view of it is `SExpr<'d>` whatever the borrow of the clause.
  - **Divergence:** a bare `WAny` is not an elision slot. `fn f(a: WAny) -> P<'_>` is still E0106; write `WAny<'w>`.
- **A view bound from a `WAny` takes its region.** `a.view::<S>()`, `view_checked` and `child` build the view's `m` from `WAny::schema_map<'w>(self: WAny<'w>) -> &'w WMap<Wu6, WAny>`, not from a raw-pointer cast.
  - Before W1b, a `&str` read through such a view outlived the `Writ` the `WAny` came from (fail/schema_view_wany_outlives_writ_fail, fail/schema_view_checked_wany_outlives_writ_fail).
  - Control: building `m` from the raw-pointer cast again admits the escape. Making `schema_map`'s output region unbounded does not, because the borrow checker gives a call's unbounded output region every argument's loans; that is stricter than rustc, which lets the caller choose.
- **The same class in the stdlib.** 22 accessors resolved a `WAny` to a reference with an unbounded region (`as_map<'a>(self: WAny) -> &'a WMap`, `as_wstr`, `as_array`, WQL's `tom_at`, …), each with a comment that the `WAny`'s region had no name. They now take `WAny<'a>`. `WAnyMut` holds raw pointers and is not `#[borrow_carrying]`, so its two accessors are unchanged.
- **E0107 for lifetime arguments, as rustc.** The arity check skipped every type declaring no lifetime, so `Q<'a>` for `struct Q { v: i64 }`, `Option<'a, i64>` and `WAny<'a, 'b>` were accepted. They are refused once declarations are collected (the prepass stub and a type declaring none look alike when the reference is resolved): fail/lifetime_args_on_plain_type_fail, fail/borrow_carrying_two_lifetime_args_fail.

### W2. Presence and defaults

- `f: Option<T> = N`: absent ⇔ `None`. A write of `None` removes the key. This is WQL D4's STRICT decision.
- A non-`Option` field is required. `view_checked` refuses a document missing a required field without a default; the trusted `view` assumes well-formed input, as today.
- A default: `#[default(expr)] f: T = N`, a const expression of `T` (as serde's `#[serde(default = …)]`; an attribute keeps the grammar unchanged). An absent field reads as the default. Defaults are never written: `make` does not store them (Cap'n Proto, protobuf 3).
- Reading an absent required field as zero stays only under the trusted `view`, documented as unchecked. (V2: an absent nested schema field panics instead; it has no zero.)

**As built.**

- `Option<T>` is a `WritField` in stdlib (`impl<'w, T: WritField<'w>> WritField<'w> for Option<T>`): an absent or null key reads `None`; `None` lowers to the null `WAny`. So a generic schema instantiated at an `Option` (`Box<Option<i64>>`) is optional with no compiler case.
- An `Option` field (or a generic field, which may be one) stores through `WMap::put`: a null value removes the key, so `None` and absence are one state and `contains` agrees with the read. A `WAny` field keeps `set`: a stored null is a value there (parse trees store null slots; `put` for every field broke three of them in the gate).
- `#[default(expr)]` is an attribute item before the field. It attaches to the next field, as a struct field's attribute does. Its argument is an expression, because the annotation grammar's literal list cannot spell `-1` or `RETRIES * 2`.
  - The expression is CTFE-evaluated at collection and must be a constant of the field's type: an integer, a float, a bool, or `&str`.
  - It is kept with the schema declaration (`schema_defaults`, persisted with the struct table), so a schema imported from a library keeps its defaults.
  - A read of a field with a default is `schema_field_or::<F>(m, key, c)`: the stored value if the key is present, else `c`. `make` stores nothing.
- Refused at compile time:
  - a default that is not a constant of the field type;
  - a default on an `Option` field (its absence is `None`);
  - any other attribute on a schema field.
- **Required.** A field is required unless it is an `Option`, has a default, or is a dynamic `WAny` (null is its absence).
  - `view_checked::<S>()` checks the schema code and then `m.contains_all(mask)` over the required keys.
  - The mask is computed for the instance (`Box<Option<i64>>`'s `val` is not required).
  - The trusted `view` checks neither, and reads an absent required field as the type's zero. Each read still checks the stored kind (V2).

### W3. Field types: nested schemas, arrays, maps, bytes

- A field of schema type `S` stores a ref to the nested document; reading it yields `S<'w>`. `WRef<S>` moves from the mem layer to stdlib/lang/writ and becomes the at-rest form of that field.
- A field `[T]` with `T: WritField` (a schema included) reads as a typed array view over the Writ array, `'w`-bound (FlatBuffers' `Vector<'a, T>`). A map field `Map<K, V>` reads as a typed map view.
- `&'w [u8]` is a field type (`bytes`).
- Writes go through the write view and the view's zone, as `&str` does today.

**As built.**

- **The conversion reads a slot.** `WritField<'w>` is `fn from_slot(s: WSlot<'w>) -> Self; fn to_wany(self, z) -> WAny`. `WSlot<'w>` is a stored `WAny` tagged with the document's region, plus the document's allocator (Cap'n Proto's `PointerReader<'a>`). One conversion now serves a map field and an array element.
  - The at-rest word is self-relative, so a slot carries the materialised value, not a `&'w WAny`.
  - A field read is `F::from_slot(m.slot(KEY))`, or `m.slot_in(KEY, z)` for a field whose value is itself a view.
  - ABI break: 0.167 → 0.168.
- **Nested schema.** `inner: Point = N` reads as `Point<'w>` and stores a ref to the nested document.
  - Every schema (and schema enum) is a `SchemaView<'w>`. The module loader writes `impl<'w, ..> logos.lang.writ.wmap.SchemaView<'w> for S<'w, ..> {}` after the schema's text, on its line, the way the `#[global_allocator]` shims are written.
  - Stdlib's `impl<'w, S: SchemaView<'w>> WritField<'w> for S` converts through the shared `{m, z}` layout. So a schema is also a sequence element and a generic schema's argument (`Box<Point>`), with no compiler case.
  - The read carries the parent view's allocator, so a wide value can be written through the nested view.
- **Sequences, maps, bytes.** The field type is the view type, as FlatBuffers' `Vector<'a, T>`. `[T]` is unsized in Rust and cannot be a by-value field.
  - `WSeq<T>`: `len`, `get`, `push`, over a heterogeneous Writ array.
  - `WDict<V>`: string keys; `len`, `contains`, `get -> Option<V>`, `set`, slot iteration (`slots`, `key_at`, `val_at`).
  - `&[u8]`: a typed `u8[]` array (wire code 2101), read as a slice of the arena.
  - Absent reads empty. They are created in the document by `Writ::seq::<T>(cap)` and `Writ::dict::<V>(cap)`.
  - Integer-keyed maps are not a field type yet.
- **A ref stays in its arena.** Storing a view, sequence or map from another document, or from a view without an allocator, panics at the write (`pass/schema_nested_foreign_doc_panics`). It is never linked as a dangling self-relative ref. Cap'n Proto copies here instead; a copy needs the target `Writ`, which a field write does not have.
- **`WRef<S>` stays in the mem layer.** A nested field is the view type itself, so `WRef` is not the at-rest form of a schema field. It remains WQL's lazy, untyped-at-rest edge handle.

### W4. A document literal typed by its schema

- `S @{ name: value, … }` builds a document of `S` in the Writ the literal targets. Sema checks every key against `S`'s field names and every value against the field's type through `WritField`.
- A missing required field without a default is refused (E0063), and so is an unknown key (E0560). `Option` fields may be omitted. A nested `@{…}` under a schema-typed field takes the field's schema.
- The literal lowers to `make::<S>()` plus field writes, or to a constant TOM image when every value is constant.
- After W4, schema-typed parameters (0012-impl-seam item 6) are a parameter of type `S<'w>`.

**As built.**

- **V1: `@S{ f: e, .. }`.** The literal is a primary expression, one more `@`-form after the existing ones (grammar node `SCHEMA_LIT`), in the slot the typed map `@<K,V>{..}` already uses for its type.
  - `S @{..}` would put a postfix `@` after an expression: `Box<i64> @{..}` parses as a comparison, and `x @{..}` is the binding form of a pattern.
  - The fields are Rust's `field_init`: `name: expr` and the shorthand `name`.
  - The nested form `@{ f: e }` has an IDENT key, which `writ_entry` refuses, so `@{"k": v}` and `@{}` keep their meaning.
- **The document is a temporary.** The value is the view `S<'tmp>` of a new document, whose `Writ` is a hidden temporary under Rust's rules for `S { m: &Writ::new() }`:
  - extended to the enclosing block in a `let` initializer (`let p = @Point{..};`);
  - dropped at the end of the statement as a call argument. So `f(@Get{key: 5})` works, and `let v = id(@P{..}); v.x` is E0716 (fail/schema_lit_stmt_temp_fail).
  - It cannot be returned from the function (fail/schema_lit_returned_fail).
  - Control: without the extension, `let p = @Point{..}; p.x` is refused.
  - The literal is the document's root.
  - No leak: valgrind reports 0 bytes in use at exit for 1000 literals built in a loop.
- **Checked as a struct literal.** An unknown key is E0560, a duplicate E0062, and a missing required field E0063. A field is required unless it is an `Option`, has a `#[default]`, or is a `WAny` (W2).
  - Each value is written through the field write path, so it is checked through `WritField` against the instance's field type (`@Box<i64>{ val: 5 }`). An integer literal takes the field's type.
- **Nested literals.** A literal written as a field's value is built in its parent's document. `@{ f: e }` takes the field's schema; `@T{..}` names it.
  - A literal written to a field of an existing view (`s.a = @{..}`) would be another document, and W3 refuses to store a ref to one. It is refused at compile time (fail/schema_lit_into_view_fail).
- **No constant image.** The literal builds at run time even when every value is constant. A constant TOM image would be a read-only `'static` view with no allocator, so the literal's type and its writability would change with the constness of its values. A constant document is `@{..}` (`WritStatic`), as before.
- **Schema-typed parameters.** These were already a parameter of type `S<'w>` since W1. A literal is passed to one directly (`sum(@Point{..})`).

### W5. Fields of associated and projected types

- `schema Get<C: Ctr> { key: C::Key = 0 }`, with `C::Key: WritField` as a where-clause, resolves at monomorphization as generic schemas do today.
- This row is what lets a container's commands be generic over `CtrClass<CFG>` (ADR 0064 D5).

**As built.**

- **A projected field converts as a parameter's does.** A field of type `C::Key` reads through `<C::Key as WritField>::from_slot` and writes through `to_wany`. The call carries the trait item, and mono names the impl once the projection normalizes, as for a field of type `T`.
  - Before W5, a body generic over `C` refused the read (`type 'C::Key' is not a WritField`). A concrete instance (`Get<M>`) already worked, because there the projection normalizes in sema.
- **The bound holds at the use.** A read or write of a field typed by a parameter or a projection needs `F: WritField` where it happens; otherwise it is E0277. A schema's bounds are not implied at a use, as a Rust struct's are not.
  - This closes a neighbour of the same class. A write `w.val = v` in a body generic over `T` carried no trait item, and mono stopped on it with an internal error, with or without the bound. An unbounded read was also accepted (fail/schema_generic_field_unbound_fail).
- **`where` on a schema.** `schema Get<C: Ctr> : code(..) where C::Key: WritField { .. }`: the clause comes before the body, as a struct's. It folds into the parameters' bounds, so every mention of an instance checks it (`Get<M>` with `M::Key = NotF` is E0277, fail/schema_where_unsatisfied_fail).
- **`CtrClass<CFG>` shape.** The test's class is a zero-field struct over a `const CFG: WritStatic`, with one impl per configuration document naming `Key` and `Val`. That is the shape of the metaclass factory's `impl CtrFamily for CtrClass<CFG>`.
  - Each instance has its own code: a `Get<ById>` document does not bind as `Get<ByName>` under `view_checked`.
  - `Option<C::Val>`, `WSeq<C::Key>` and the typed literal `@Get<ByName>{ key: "bob" }` work over projected fields with no further case.

### W6. Evolution as a comparison of type documents

- A schema's ADR 0060 type document lists its fields: code, name, type, required, `Option` or default.
- A compatible change:
  - adds an `Option` field or a field with a default on a new code;
  - removes a field and retires its code.
- An incompatible change:
  - reuses a code with another type;
  - makes an optional field required;
  - adds a required field without a default.
- Two places check it:
  - SESSION_START, where peers exchange the documents (ADR 0064 D5) and a server refuses an incompatible client schema before the first command;
  - the build, against a checked-in baseline of exported schemas, the way scripts/abi-check.sh checks abi/logos.abi.

**As built.**

- **The declaration is type document key 11.** `{0 code, 1 fields: [{0 name, 1 key, 2 presence, 3 type name, 4/5 type uid, 6 default}]}`.
  - Key 6 is a `#[default]`'s value, typed: i64 for an integer field, f64, bool, or a string. It is absent when the field has no default. Readers that never read it are unaffected. `logos-idl --cxx` reads it, so a generated accessor of an absent field answers the default, as the Logos reader does.
  - Presence is 0 required, 1 `Option`, 2 `#[default]`, 3 `WAny`, 4 retired. It is computed on the instance's field type, so `Box<Option<i64>>`'s `val` is optional and `Box<i64>`'s is required.
  - A generic instance carries its own code, the one `make` writes.
  - One C++ builder (`type_doc_schema`) makes the image for mlir-gen and for the metaprog host query `TypeH::schema_image`. The compile-time and run-time documents are identical (ADR 0060 D2, pass/schema_type_doc).
  - Readers: Logos `TypeDoc::schema_*` (logos.lang.writ.type_doc) and C++ `TypeDoc::schema_*` (logos/writ/type_doc.hpp).
- **`#[retired]` removes a field and keeps its code.** The field stays declared, as protobuf's `reserved`.
  - Reading it, writing it, or giving it in a literal is an error.
  - It takes no `#[default]`, and it is never required.
  - Another field on its code is the existing duplicate-key error.
- **The comparison.** Logos `logos.mem.writ.schema_evo` and C++ `logos/writ/schema_evo.hpp` give the same reasons, and the writ_xparity battery compares them over corpus schema documents (`SCHEMAEVO` lines).
  - **Codes, not names.** Fields pair by code, so a rename is compatible.
  - **`schema_compat(a, b)`** is what peers check. It refuses three things:
    - another schema code;
    - one code with two types, a retired field's included;
    - a field required on one side that the other side does not declare, has retired, or does not require.
  - **`schema_evolves(old, new)`** is what the baseline checks: `schema_compat`, plus every code `old` declares is still declared in `new`, live or retired.
- **Divergence from the decision text: removing a required field is incompatible.** An old reader requires the field, so a new writer must keep writing it. Only a field that is not required may be retired. "Makes an optional field required" is checked in both directions for the same reason.
- **The baseline.** Every pub schema has a `wschema` record in abi/logos.abi: `code=N|name@key:presence:type|..`, 22 in the stdlib today.
  - `logosc --abi-diff` judges a changed record by `schema_evolves`, and prints the reasons under it. An incompatible change is BREAKING, so it needs a minor bump. A dropped record is BREAKING, as a dropped type is.
  - scripts/abi-check.sh plants two canaries through the same differ. A base with one more required field must read BREAKING, because the build dropped a required field. A base missing one field that is not required must read PRESERVING, because that is an added optional field.
- **SESSION_START.** `Session::add_schema(TypeDoc, root)` declares a schema a side reads and writes. The client sends its documents in the connection metadata (`SCHEMAS`, key 2).
  - The server compares each document with its own of the same code. If any pair is incompatible, the server sends its acknowledgement with `REFUSED` (key 3, one reason per line) and closes the session.
  - The client's `start()` then fails with `schema_refused`, and `refusal()` gives the reasons.
  - A schema only one side declares is not compared.
  - Test: hrpc_exerciser_session over the corpus's schema images. It is now registered in lt with the other two hrpc exercisers, none of which lt ran before.
  - The exercisers had never run, and they hid a defect. `handle_call` moved the handler out of the registry, so an endpoint's second call jumped to null. The handler now stays in the registry.
- **Not compared.**
  - Default values: a changed default reads as compatible.
  - `schema enum`: it has no key 11 yet.
  - The type uid: the type name is what is compared, because a uid is per build.

### Deferred

More than 52 fields: the `WritMap` store trait and a non-TOM backing (ADR 0011 §6, impl plan Inc 2). ADR 0011 §7 keeps the seam, and no row here forecloses it. The same goes for mixed-kind `schema enum` and the `lir_schema.hpp` migration.

## Rows

| Row | What | Test |
|---|---|---|
| W1 | `S<'w>`: views borrow their `Writ` | DONE: fail/schema_str_field_outlives_writ_fail, fail/schema_str_field_writ_dropped_fail, fail/schema_view_outlives_writ_fail, fail/schema_view_elided_return_e0106_fail; pass/schema_view_region |
| W1b | `WAny<'w>`: a view bound from an erased handle takes its region | DONE: pass/schema_view_wany_region; fail/schema_view_wany_outlives_writ_fail, fail/schema_view_checked_wany_outlives_writ_fail, fail/lifetime_args_on_plain_type_fail, fail/borrow_carrying_two_lifetime_args_fail |
| W2 | `Option<T>` fields, required fields under `view_checked`, `#[default]` | DONE: pass/schema_option_field, pass/schema_default_field, pass/schema_checked_required (a runtime refusal, so a pass test), pass/schema_default_pkg; fail/schema_default_mistyped_fail, fail/schema_option_default_fail, fail/schema_field_unknown_attr_fail |
| W3 | nested schema fields, `WSeq<T>` / `WDict<V>` fields, `&[u8]` | DONE: pass/schema_nested_field, pass/schema_array_of_schema, pass/schema_nested_foreign_doc_panics; fail/schema_seq_elem_outlives_writ_fail, fail/schema_nested_view_outlives_writ_fail |
| W4 | `@S{…}` typed literal | DONE: pass/schema_typed_literal; fail/schema_lit_{missing_field,unknown_field,mistyped_field,returned,stmt_temp,into_view}_fail |
| W5 | associated-type fields | DONE: pass/schema_assoc_type_field (over a `CtrClass<CFG>`-shaped class); fail/schema_assoc_field_unbound_fail, fail/schema_where_unsatisfied_fail, fail/schema_generic_field_unbound_fail |
| W6 | evolution check over type documents: SESSION_START and the build baseline | DONE: pass/schema_type_doc, pass/schema_evolution (a pair per compatible and incompatible case), pass/schema_retired_literal_omits, pass/writ_xparity_corpus (SCHEMAEVO, Logos = C++); fail/schema_retired_{read,write,literal,default,reuse}_fail; hrpc_exerciser_session; abi-check schema canaries |

## Open questions

- **V1.** RESOLVED (W4): `@S{…}`. `S @{…}` would put a postfix `@` after an expression, so `Box<i64> @{…}` would parse as a comparison, and `x @ …` is a pattern's binding form.
- **V2.** RESOLVED: `view` stays public and safe, because every read checks the stored kind (Cap'n Proto's model, not FlatBuffers' `root_unchecked`). See "V2 as built".

**V2 as built.**

- **The question had a hole under it.** Both `view` and `view_checked` read a document of another schema as other objects, from safe code:
  - two peers' versions of one schema disagreeing on a field's kind (a string where the reader has a nested schema, an integer where it has a `WSeq`): `view_checked` returned `Some`, and the read dereferenced the string's bytes or the integer's bits (SIGSEGV);
  - an absent required nested field under `view` (a null handle read as a map);
  - `view_checked` over a `WAny` that is a Pod;
  - `view` accepted any receiver and reinterpreted it as a map: `5i64.view::<S>()`, `(&p).view::<S>()` for any struct, a raw pointer outside `unsafe`, and a `Writ` itself rather than its root.
- **Two Rust precedents.**
  - FlatBuffers: `root::<T>()` runs a `Verifier` over the whole buffer, so accessors read unchecked; `root_unchecked` is `unsafe fn`.
  - Cap'n Proto: `get_root` is safe because every accessor checks the pointer it follows.
  - **Chose Cap'n Proto.** A document reaches safe code only through Writ's own constructors: an image from bytes is adopted by `unsafe fn writ_from_bytes`, which states that it is not validated. So every handle in safe code points at a well-formed object with its type tag, and a read needs one tag compare, on the paths that already dereference.
  - **FlatBuffers was priced and not taken.** It needs a verifier that mirrors each field-read lowering (scalar, `&str`, nested schema, `Option`, default, `WSeq`, `WDict`, `&[u8]`, type parameter), and an `unsafe` block at about 420 `view` sites (368 in stdlib, most of them WQL reading its own IR through `WRef<S>`).
- **Reads check the kind.** A mismatch reads as the field's empty value, the convention `as_wstr` and `as_f64` already had:
  - `WSeq<T>` that is not an array, and `WDict<V>` that is not a string-keyed map: empty;
  - `&[u8]` that is not a `u8[]` typed array: empty;
  - an integer that is neither a Pod nor a boxed `W_I64`/`W_U64` (`as_i64`, `as_u64`): 0.
- **A nested schema has no empty value, so reading one that is not a schema document panics.** This covers an absent required nested field, and `Option<S>` holding another kind of value (absence is `None`). `WAny::schema_map`, which every view from a `WAny` binds through, panics likewise. A panic is safe; `view_checked` is the way to get `None` instead.
- **The receivers.**
  - A view is bound over a `WAny` (or `&WAny`), a `&WMap<Wu6, WAny>`, or a `Writ`, whose root it binds (`get_root`). A named `Writ` is borrowed in place.
  - A raw `*const WMap` is dereferenced, so the bind is an unsafe operation (E0133).
  - Anything else is refused at compile time.
  - `view_checked` over a `WAny` tests it first (`is_tinymap`) and gives `None`, before `schema_map` could panic.
- **What `view_checked` adds is the schema's identity:** the code and the required fields. It does not check field kinds ahead of the read; a field of the wrong kind reads as above.
- **Tests.**
  - pass/schema_read_kind_mismatch: two versions of one schema; `view_checked` over a Pod and over a string; a `Writ` root.
  - pass/schema_view_over_non_document_panics, pass/schema_absent_nested_field_panics: both SIGSEGV before V2.
  - fail/schema_view_non_document_receiver_fail, fail/schema_view_raw_pointer_needs_unsafe_fail.
  - Control: the stdlib readers at their previous revision fail all three pass tests (exit 1, 139, 139).
