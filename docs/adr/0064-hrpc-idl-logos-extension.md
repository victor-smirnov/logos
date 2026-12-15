# ADR 0064. HRPC IDL: a Logos extension for an object graph addressed by command documents

Status: PROPOSED. Direction set by User: «IDL у нас — подмножество (диалект) Logos, ориентированное на модель RPC над объектами», refined: «logos-idl — это только отдельный драйвер. А так, это тот же самый logosc, и IDL — просто расширение Logos»; containers' API becomes command-based over Writ documents; a separate compiler `logos-idl` (sema, mono, metaprog) emits C++ artifacts; answers to Q1–Q4 of the first draft are folded into D3–D6.

## Problem

Memoria exposes a graph of objects: a store, the snapshots derived from it, the containers inside a snapshot. Their API is moving from function calls to commands: a command is a Writ document, the result is a Writ document. Commands cost nothing in Logos (Writ is native), and they need only thin sugar wrappers in C++ and other client languages, because a document is built and read in place.

The objects have complex types. A container is `CtrClass<CFG>`, and its key, value, entry and operation set are derived from `CFG` by metaprograms (ADR 0021, ADR 0059). An interface that names "a container" without these types is untyped at the boundary; one that names them must be able to run those metaprograms.

The IDL that exists does neither:

- `.hrpc` (tools/peg_gen_cpp/grammars/hrpc.peg) is protobuf-shaped: messages, enums, services of functions. It has no type parameters, no objects, no references.
- `hrpc_gen` (782 lines) emits C++ stubs only.
- HRPC itself (docs/internals/hrpc.md) has no object references: a call addresses an endpoint by a 256-bit EndpointID.

## Precedent

- **Cap'n Proto RPC**: interfaces are types, a capability (object reference) is a value that can be passed and returned, and promise pipelining calls a method on a result before it arrives. Its generics are erased to AnyPointer on the wire: the receiver does not know the instantiation.
- **Gremlin (Apache TinkerPop)**: a traversal is a value, a sequence of steps over a property graph that the server evaluates. This ADR's pipelining has that shape: a chain of commands over the object graph as one document.
- **tarpc**: a Rust trait is the service declaration, and a macro derives the client and the dispatch. Its service trait cannot be generic.
- **protobuf/gRPC**: no type parameters; the schema is a separate language with its own checker.
- **C++26 P2996 / Zig comptime**: for running the type-deriving metaprograms at IDL compile time.

No precedent combines a parametric interface language with instantiations known on the wire. That part is Logos design.

## Decision

### D1. The IDL is a Logos extension; `logos-idl` is a driver of `logosc`

- Interfaces (D3), command schemas (D2), `Ref<I>`, `In`/`Out` and the instantiation list (D5) are Logos language constructs, available in any Logos program. No separate IDL language, no separate compiler.
- An "IDL file" is ordinary Logos source that declares an API: interfaces, schemas, types, consts, `use`, metaprogram calls, `export` instantiations. Canon implements it, and a Logos client calls it in the same program (D4).
- Entirely in Logos (both sides Logos) there is no separate codegen: an interface call is a Logos call that builds the command document, compiled by `logosc` as any code.
- In IDL mode, `logos-idl` (a `logosc` driver) runs the same parse, sema, mono and metaprog and attaches the TARGET driver of D6 (C++, Java, …) for the codegen of that language. Nothing in the front end knows which driver runs it.
- Whether an IDL file may define its own metaprograms is open (U2).

### D2. Commands and results are native documents

- A command is a Writ document of a schema; a result is a document of a schema.
- `struct` is too weak to describe them: it has no optional members, no open maps, no unions over documents, no field codes. Schemas (ADR 0011) carry field codes (the wire keys), `schema enum` unions, and Writ arrays and maps.
- Where schemas fall short, the IDL needs Writ integration that Logos does not have yet; see U1.

### D3. An interface is a set of commands spelled as methods

```
pub interface Snapshot {
    fn container<C: CtrSpec>(&self, name: &str) -> Ref<Container<C>>;
    fn commit(&self) -> Result<SnapshotId, StoreError>;
}

pub interface Container<C: CtrSpec> {
    fn find(&self, k: C::Key) -> Option<C::Value>;
    fn upsert(&self, e: C::Entry) -> Result<(), CtrError>;
    #[command(Scan)] fn scan(&self, from: C::Key, out: Out<Page<C::Entry>>) -> Result<(), CtrError>;
}

schema Scan<C: CtrSpec> : code(..) { from: C::Key = 1, limit: u32 = 2, reverse: bool = 3 }
```

- The canonical form is (b): each method IS a command schema. A method without `#[command]` gets its schema derived from its parameters: name = the method, fields = the parameters, codes in order.
- When a command needs what a parameter list cannot say (optional fields with defaults, a nested document, fixed codes for evolution), it is written as a schema and the method binds it with `#[command(S)]`. Its parameters are then the schema's fields.
- The method spelling (a) is sugar over (b), native enough that it reads as (a). Calls in Logos are method calls; on the wire every call is the command document.
- `In<T>` / `Out<T>` parameters are the call's HRPC channels (N inputs, M outputs, numbered by order).
- `Ref<I>` (D7) is a result or parameter that is an object.
- Whether `interface` is a new item keyword or a `trait` with an attribute is open (U3). The semantics above do not depend on it.

### D4. An interface is a specification with independent implementations

- The abstract container interface is part of the specification, written in IDL.
- Canon implements it on the Logos side: `container_item` / the factory (ADR 0021) emit the impl of `Container<C>` for `CtrClass<CFG>`.
- C++ metaprograms implement it on the Memoria/C++ side, independently.
- Both implement the same command documents, so a differential test runs one command stream against both and compares result documents (the oracle shape of the box/dyn exhaustive gates).

### D5. Parametric interfaces, monomorphized

- Interfaces and schemas take type parameters, associated types (`C::Key`) and value parameters (a Writ document, as `CtrClass<CFG>`). This is the main difference from protobuf.
- `logos-idl` monomorphizes. An IDL file lists the instantiations its clients use (`export Container<UsersCfg>;`), and mono closes them over everything they reach: the result types, the `Ref<..>` targets, the command schemas. The output is a set of concrete Logos types and interfaces.
- The identity of an instantiation is its resolved name in ADR 0060's display form (type document key 2), never a written alias. The endpoint and command codes of an instantiation derive from that name (FNV-1a with the four seeds of `endpoint_id_from_name`), so two programs agree with no registry.
- The instantiation's type documents (ADR 0060) go with the interface description (D6) and can be exchanged at SESSION_START. A peer compares the client's document of `UsersCfg::Entry` with its own before the first command.

### D6. Backends: a concrete Logos type maps to a target type by substitution

`logos-idl` emits:

1. **The description document**: every monomorphic interface, command schema and type document as one Writ document. This is the input of every backend and the artifact two peers exchange.
2. **C++**: a generic Logos type maps to a C++ template, and an instance maps to the template with mapped arguments substituted.
   - Example: `Container<UsersCfg>` → `memoria::Container<memoria::idl::UsersCfg>`; `Option<T>` → `std::optional<T'>`; a schema → a generated view class over the document (the sugar wrapper).
   - The mapping table (Logos path → C++ template, parameter order) is declared in the IDL by attribute on the generic type (`#[cxx(template = "memoria::Container")]`) or by a binding file per target (U4).
3. **Languages without monomorphized generics (Java)**: one generated concrete class per instantiation, behind a generic interface. The user programs against `Container<K, V>` and never sees the class name. The link is static.

### D7. Object references and pipelining (an HRPC extension)

**References.**
- `Ref<I>` is a session-scoped capability: an object id (a random 256-bit EndpointID, the header's optional field) plus the type document of `I`.
- A session keeps export and import tables, as Cap'n Proto does.
- Release is a command; closing the session releases everything.
- This is an extension: plain HRPC calls and the frame format do not change.

**Pipelining.**
- Because commands are documents, a pipeline is a document: a sequence of steps, where a step's target or argument may be the result of an earlier step (a promise is a step index).
- `store.snapshot(s).container::<UsersCfg>("users").find(k)` is one document and one round trip, evaluated by the server as a Gremlin traversal.
- `logos-idl`'s sema types the chain through the interfaces. The C++ backend emits a fluent builder that appends steps.

**A pipeline is the low level of a query plan.**
- A typed pipeline document can be JIT-compiled on the server: the steps are commands of known instantiations, so the compiled form calls the implementations directly, with no per-step dispatch or document round trip between steps.
- On both sides (Logos/Canon and Memoria/C++), that compiled pipeline is the bottom level of the Query Engine's plan. A query plan lowers to pipelines of interface commands, so one plan runs over either implementation of the interface (D4).
- Constraint on D2/D3: command documents and their result types must stay statically typed per instantiation, which D5 provides. A step whose type is known only at run time would block compilation.

## Rows

| Row | What | Acceptance |
|---|---|---|
| I0 | Census: Writ integration that schemas lack for D2 (U1); the earlier deferred work, located and priced | DONE: the census is ADR 0065's Problem table; its rows W1–W6 are the work |
| I1 | `interface` (or trait form, U3) declarations through sema: methods, `#[command]`, `In`/`Out`, `Ref<I>` | DONE: pass/idl_interface_decl; fail/idl_{mut_self,no_receiver,default_body,lifetime_param,non_wire_param,ref_not_interface,channel_result,command_fields_disagree,command_not_interface}_fail |
| I2 | Method → command schema derivation; command codes from the instantiation name | DONE: pass/idl_command_schema; fail/idl_command_channel_spelling_fail |
| I3 | `logos-idl` driver: parse/sema/mono/metaprog over an IDL file, `export` instantiations, description document out | DONE: pass/idl_describe_store + logos_09_idl_describe (tests/logos/idl/idl_describe_store.desc); fail/idl_export_{not_interface,arity,generic_method,word}_fail |
| I4 | C++ backend: template mapping, schema view classes, client stubs | DONE: logos_09_idl_cxx (tests/logos/idl/idl_cxx_kv{.logos,_client.cpp,.expected}); pass/schema_code_generic_body, pass/schema_bytes_field_kind |
| I5 | Canon implements the container interface (D4) | DONE (fixed-width ordered_map families; `&str` key / VLE value = I5b): pass/idl_canon_ordered_map, pass/idl_describe_canon + logos_09_idl_describe |
| I5b | The container interface over `str` keys and values: the owned `String` as a wire type for `C::Key`/`C::Value` | DONE: pass/idl_canon_str_map (CoW and unbounded families), logos_09_idl_cxx `greet` |
| I6 | `Ref<I>` export/import tables, release | DONE: pass/idl_ref_tables (a bank and its accounts), logos_09_idl_cxx `count(Ref)` + Release |
| I7 | Pipelining documents (D7) | DONE: pass/idl_pipeline, logos_09_idl_cxx `Pipe` chain (one round trip = three calls) |
| I7b | JIT of a pipeline document: compiled form equal to the interpreted one (results), measured against it (time) | the I7 chain compiled; the low level of the Query Engine plan |
| I8 | Differential gate: the same command stream against Canon and Memoria/C++ | identical result documents |
| I9 | Java (or another erased-generics) backend | per-instantiation classes behind an interface |

## I1 as built

- **An interface is a trait marked `#[interface]`** (U3). The grammar is unchanged, and an interface is implemented locally like any trait: a mock, an in-process object. The attribute is declared by `logos.lang.idl` (an `#[annotation]` datatype), so a program that writes it names that package.
- **`logos.lang.idl`** declares the signature types, each a lang item, so sema knows them by identity, not by a name a user's type could take:
  - `Ref<I: ?Sized>` (`idl_ref`): an object reference, written `Ref<dyn I>` (Rust 2021 spells a trait object `dyn`); it holds the 256-bit object id;
  - `In<T>` (`idl_in`) and `Out<T>` (`idl_out`): the call's channels.
- **Sema judges an interface once every declaration is collected** (a method may name a schema or an interface declared after it). Each method:
  - takes `&self`. An object is shared by every holder of a reference to it, so `&mut self`, `self` and associated functions are refused;
  - has no default body: the interface is a specification (D4);
  - declares no lifetime parameter, because a command document carries no borrows. This is the "method generics outside D5" refusal; type parameters stay, decided per instantiation;
  - takes and returns what crosses the wire, which the stdlib states as a trait, `logos.lang.idl::Wire` (serde's `Serialize` as a bound sema checks): a `WritField` type (scalars, `&str`, schemas, `WSeq`, `WDict`, `&[u8]`, `Option` of them), `Ref<I>`, `Option<Ref<I>>`, and `Result` of wire types.
  - Sema adds what a bound cannot say: every `Ref` in the type names an `#[interface]` trait (`Ref<dyn I>`), and `In<T>`/`Out<T>` appear only as a whole parameter, with `T: Wire`.
  - A type naming a type parameter or a projection (`C::Key`) is decided per instantiation (I3).
- **`#[command(S)]`** binds a method to the schema S. Its parameters, channels aside, must be S's fields in order, by name and type; on any other trait the attribute is refused.
- **Tests.**
  - pass/idl_interface_decl: `Snapshot`, `Store` and `Container<C: CtrSpec>` with a `C::Key` parameter, a `Ref<dyn Store>` result, `Result`/`Option` results, `In`/`Out` channels and a `#[command(Scan)]` method, implemented and called locally.
  - Nine fail tests, one per refusal. Control: without the check, the eight that it makes compile.
- **Not here:** deriving a method's schema (I2), the driver (I3), wire forms of `Ref` and the channels (I4, I6).

## I2 as built

- **A method of an `#[interface]` trait that names no schema gets one**, derived when the file is loaded, as the schema's `SchemaView` impl is (ADR 0065 W3): `fn find(&self, k: i64, name: &str)` in `trait Store` gets `schema Store__find : code(C) { k: i64 = 0, name: &str = 1 }`, and the method gets `#[command(Store__find)]`.
  - The source name is `Trait__method`: D2's command is named by the method, but two interfaces of a package may share a method name, and a schema is a package's type.
  - The fields are the parameters in order, keys from 0 (D2 "codes in order"); the receiver and the call's channels (a parameter spelled `In<..>`/`Out<..>`) are left out.
  - The schema takes the trait's and the method's type parameters and the trait's `where`; it is `pub` when the trait is.
- **The code.** C is a new category, `CAT_COMMAND` (0x0009 in the top 16 bits), over the FNV-1a of `package::Trait::method`. A generic interface's instances (`Bag__put<i64>`) get their own codes from their resolved names, as every generic schema instance does (ADR 0065 W5), so two programs agree with no registry.
- **Sema judges a derived schema as a written one** (I1's `#[command(S)]` check). A program's own type named `In` is not a channel: the parameter is missing from the derived schema, and the check refuses the method. The messages say "its command `S`", which reads for both.
- **The text is inserted on existing lines** (the attribute before the method, the schemas after the trait's `}`), so line numbers are unchanged; a column on such a line is off by the insertion.
- **Tests.**
  - pass/idl_command_schema: the type documents of `Store__find`, `Store__scan` (a channel left out) and `Log__tail<i64>` (a trait `where`) equal hand-written schemas field by field (name, key, presence, type); a method with no parameters gets an empty schema; the codes are in the command category and distinct; `Bag__put<i64>` and `Bag__put<bool>` differ and `make` writes the document's code; a command document is built and read as any schema's.
  - fail/idl_command_channel_spelling_fail.
  - Control: without the derivation both fail.
- **Not here:** the 256-bit endpoint ids from the four seeds of `endpoint_id_from_name` (I6); the description document (I3).

## I3 as built

- **`export I<A, ..>;`** is an item: `export` is a contextual lead word (a keyword would take the identifier from Rust code), the item's last grammar alternative (`IDL_EXPORT`). Sema refuses another word, a trait that is not an `#[interface]`, a wrong argument count and an argument naming a type parameter.
- **Sema closes the exports** once every item is lowered (D5): each export at its arguments, then every interface a `Ref<dyn J<..>>` in a signature names, at the arguments the `dyn` carries. For each method:
  - its types are substituted and every projection over a concrete self reduced (`C::Key` → `i64`);
  - the parameters split into the command's fields and the channels `In<T>`/`Out<T>`;
  - its command is the schema at the instance (`Container__find<UsersCfg>`, a written `#[command(Scan)]` as `Scan<UsersCfg>`; a schema's type parameters take the interface's arguments by name), with the code the instance writes (ADR 0065 W5).
  - A method generic over its own parameter has one command per instantiation, which no export lists: refused at the export. Listing method instantiations is open.
- **The driver.** `logos-idl` is `logosc` under that name (a symlink beside it; `--emit-idl` is the same switch). It runs parse, sema, metaprog and the borrow check as any compile and stops before mono: sema's closure is the description, so mono adds nothing. Without `-o` it prints the document's SDN text; with `-o` it writes the Writ image.
- **The description document** (D6.1), integer keys as ADR 0060's:
  - `{ 0 version (1), 1 interfaces }`; an interface `{ 0 name, 1 methods }`, its name the ADR 0060 display form (`idl_store.Container<idl_store.UsersCfg>`);
  - a method `{ 0 name, 1 command (display name), 2 the command's schema document (ADR 0065 W6 key 11: code and fields), 3 inputs, 4 outputs, 5 result }`; a channel `{ 0 name, 1 element type }`.
  - A type is named by its display form. Its full ADR 0060 document (layout) is what peers exchange at SESSION_START (I6).
- **A display-form defect fixed on the way.** ADR 0060 Q5 qualifies a nominal type by its package, as `std::any::type_name` does, but a `dyn` trait was printed bare (`Ref<dyn Snapshot>` beside the interface `idl_store.Snapshot`). It is now qualified as a nominal (`dyn idl_store.Snapshot`).
- **Tests.**
  - pass/idl_describe_store is the IDL file and also a program. Its `main` prints the code `make` writes for each command.
  - logos_09_idl_describe (tests/logos/idl_describe_gate.sh) checks its description equals tests/logos/idl/idl_describe_store.desc. The shape was checked by hand: Store → Snapshot → Container<UsersCfg> by their Refs, projections reduced, `Scan`'s fixed keys, `out` an output channel of `i64`.
  - The gate also checks the description's command codes equal the program's, so two producers agree on every number. Inverted probes: a changed type name and a changed code each redden the gate.
  - Four fail tests, one per refusal.
  - Control: without the closure the gate and the generic-method test fail; without the export item, all five.
- **Not here:** the C++ backend (I4); the image form is written, not yet read back by a consumer (I4 reads it).

## I4 as built

- **The server side: dispatch.** For each `#[interface] trait I<P..>`, the expansion that derives the command schemas (I2) also writes `I__dispatch<P.., O: I<P..>>(obj: &O, cmd: WAny, h: &Writ) -> Option<WAny>`.
  - It tries each method's command by `view_checked::<Cmd<P..>>()` (its code). On a match it calls the method with the command's fields and the channels `In::at(k)`/`Out::at(k)`, then copies the result into `h` (`idl::reply`). `None` means no command of `I`.
  - A method with no result replies null (`idl::no_reply()`). A method generic over its own parameter is not dispatched (I3 refuses to export it).
  - The bounds are the wire bounds (`WritField`) on each atom of a signature that names a parameter (`T`, `C::Key`); atoms inside a `Ref<..>` are excluded. The atom is bounded, not the composite: `where Option<C::Value>: WritField` does not parse (see Found).
- **Wire forms** (Logos and C++ alike):
  - A `Result` is a one-entry tiny map: key 0 is `Ok`, key 1 is `Err` (`impl WritField for Result<T, E>`).
  - A `Ref<I>` is its 32-byte id as a `u8` typed array (Writ type 2101), little-endian words.
  - An integer takes the width Writ gives it: `u8`/`u16`/`i8`/`i16` as exact pods; a wider signed one inline (`i56`) or boxed `I64`; `u32`/`u64` boxed `U64`; floats boxed.
- **`WritField::copy_to(self, dst: &Writ) -> WAny`**, a default method. It writes the value into another document; a composite (a schema, `Option`, `Result`, `WSeq`, `WDict`, `WAny`) is deep-copied by `compactify`. This is how a reply built in the server's own document leaves it, as Cap'n Proto copies a struct between messages. ADR 0065 W3's panic on a foreign document's value in a field write stays: crossing documents is explicit.
  - The trait's vtable gains a slot, so this is an ABI break: 0.170.0.
- **The description document gains key 2**, the schemas reachable from fields, results and channels (commands aside): `[{ 0 display, 1 schema document }]`. A backend needs them to generate their views.
- **The C++ backend: `logos-idl --cxx [-o x.hpp]`.** It reads the description image (as I3 writes it) back through Writ/C++, and nothing else of the compiler, so a backend is a consumer of the D6.1 artifact.
  - **Names.** A display name is parsed into a type tree (lifetimes erased). A nominal `a.b.N<A..>` becomes `::a::b::N<A'..>`: a generic one is a variadic primary template plus one explicit specialization per instance in the description.
  - **The built-in table:**

    | Logos | C++ |
    |---|---|
    | `Option<T>` | `std::optional<T'>` |
    | `Result<T, E>` | `std::expected<T', E'>` |
    | `WSeq<T>` | `logos::idl::Seq<T'>` |
    | `WDict<V>` | `logos::idl::Dict<V'>` |
    | `WAny` | `logos::writ::Object` |
    | `&str` | `std::string_view` |
    | `&[u8]` | `std::span<const uint8_t>` |
    | `Ref<dyn I>` | `logos::idl::Ref<I'>` |
    | `()` | `void` |

    Any other type is refused by name.
  - A nominal the description names only as an argument (`UsersCfg` in `Container<UsersCfg>`) becomes an empty tag struct.
  - **A schema** becomes a view class over its document's tiny map:
    - `idl_code`;
    - `idl_required`, the mask of its required keys;
    - `make(doc)`;
    - `view(Object)`, which refuses another code or a missing required field;
    - per field, a getter and `set_f`. A retired field is omitted.
  - **An interface** becomes a client class over an abstract `logos::idl::Channel` (`call(ObjectId, image) -> expected<WritCtr>`). Each method builds its command, sends the image and reads the reply as `expected<Reply<R>>`. The reply keeps the result document alive.
  - A C++ keyword or a generated member's name gets a trailing `_`.
  - The runtime is header-only, `include/logos/idl/runtime.hpp`, over Writ/C++. It ships in the `writ` component, so a client links Writ/C++ and nothing else.
- **U4 resolved (for now):** the table is built into the backend for the stdlib's wire types. A user type is either a schema of the description (a view) or a tag, so no mapping is declared yet. A binding to a foreign template (`memoria::Container`) is the first case that needs one, and arrives with I5/I8, attribute first.
- **Found and fixed on the way:**
  1. **The code of a schema instance in a generic body.** Sema folded the code of the spelled name (`Get<C>` hashed as written), so `make`, `view_checked` and a schema-enum match in a body generic over `C` used a code no instance writes: generic dispatch returned `None` for everything. Now an instance whose arguments name a type variable (or projection, CFG slot, const) takes its code at mono (`type_code_of`), from the resolved instance. pass/schema_code_generic_body.
  2. **A bytes field was stored as a string.** `&[u8]` and `&str` are both slices to sema's method index, and a schema field's `to_wany`/`from_slot` was the first candidate there: `&str`'s. A Logos round trip agreed with itself; a C++ peer read a string where the schema says bytes, and the bytes a C++ writer stored read back empty. The candidates are now filtered by the impl's self. pass/schema_bytes_field_kind checks the stored Writ codes (130, 2101).
  3. **A `#![no_main]` object had no statics.** Any program without `fn main` was taken for a library (`--emit-module`): its statics were external declarations, and their initializer, which only `main`'s prologue calls, was never emitted. A Logos server linked into a C++ program had an undefined `idl_kv$KV`. Now such an object owns its statics. Its dispatch-table and static initializers run from an ELF constructor (`llvm.global_ctors`), as a C++ translation unit's dynamic initialization does.
- **Found, not fixed:** a composite where-subject (`where Option<T>: Tr`, legal in Rust) does not parse. The dispatch bounds the atoms instead. A grammar row, with its own fail and pass tests.
- **Tests.** logos_09_idl_cxx (tests/logos/idl_cxx_gate.sh) runs, for each tests/logos/idl/idl_cxx_*.logos (an IDL file that is also its `#![no_main]` server):
  - generates the header and compiles it alone with `-Werror`;
  - compiles the server;
  - compiles `<name>_client.cpp` against the header, links the two into one process, and diffs its output against `<name>.expected`. Those values were derived by hand; the client notes each derivation.
  - idl_cxx_kv covers:
    - both interfaces: `Store`, and the generic `Container<UsersCfg>` reached through the `Ref` `users()` returns;
    - every scalar width;
    - `&str` and `&[u8]` arguments;
    - a `WSeq` the client built in its own document;
    - a schema result built in the server's document;
    - a schema argument;
    - `Result` both ways, `Option` both ways, and a no-result method;
    - a written `#[command(Scan)]` with an `Out` channel;
    - a misrouted command (`no_command`) and an absent object (`transport`);
    - the view's refusals (a missing required field, another code);
    - a static with a non-zero initializer, counted per command.
  - Controls, each reverted alone:
    - without (1): the gate (`find` → `no_command`) and schema_code_generic_body fail;
    - without (2)'s read filter: the gate (`echo 5`) and schema_bytes_field_kind fail; without its write filter: schema_bytes_field_kind;
    - without (3)'s owned statics: the link fails (`undefined reference to idl_kv$KV`); without its constructor: `served 18`, the initializer never run.
- **Not here:**
  - The channels: a client method takes no `In`/`Out` parameter and the server sees each channel by its number. Streams over a session are I6.
  - Export and import tables: the client addresses an object by the id a `Ref` carries; the in-process channel of the test maps id word 0 to an object. That is I6.
  - The `#[cxx(template)]` binding (U4) arrives with I5/I8.

## I5 as built

- **The interface** is stdlib: `logos.lcm.canon.idl` (stdlib/lcm/canon/idl.logos).
  - `CtrSpec { type Key; type Value; }` reads the key and value types off a configuration.
  - `#[interface] OrderedMap<C: CtrSpec>` has four commands: `find(k) -> Option<V>`, `upsert(k, v) -> Result<Option<V>, &str>` (the value replaced), `remove(k) -> Result<Option<V>, &str>`, and `size() -> u64`. The error is the store's refusal by name (`StoreError::name`).
  - Its command schemas and `OrderedMap__dispatch` are derived as for any interface (I2, I4).
- **Canon implements it** (D4). For each ordered_map family whose key and value are fixed-width, the factory emits (`emit_ordered_map_interface`, container_item.logos):
  - `impl CtrSpec for CtrClass<CFG>`;
  - `impl OrderedMap<CtrClass<CFG>> for Served<Handle>`, which forwards to the handle's `find` / `replace_and_return` / `remove_and_return` / `size`.
- **`Served<H>`** wraps the handle in a `RefCell`, so each command borrows the handle for its duration, and a write borrows it exclusively. An interface method takes `&self` (I1 refuses `&mut self`: an object is shared by every holder of a reference), while a handle writes through `&mut self` (ADR 0025 §7). The wrapper is where the two meet. `into_inner` gives the handle back.
- metaclass.logos imports the module (the hub rule: an emitted `use` cannot load a module).
- **Not here (I5b):** families with a `&str` key or a variable-length value.
  - `C::Key = &str` would need a lifetime on an associated type. The value is read as `&[u8]` borrowed from the handle.
  - They need an owned wire type (`String`, `Vec<u8>` as WritField) and the interface's types in owned form. That is a design step of its own.
  - Row-key (tuple) families are also left out.
- **Found and fixed on the way:**
  1. **An imported interface was described with no methods.** Its methods were read from the AST of the program's own files (`idl_methods_`), so `export OrderedMap<..>` of a stdlib interface listed none, and did so silently. Now each `#[interface]` method keeps its parameter names and its command in the archived trait (`SemaTraitMethodInfo::idl_param_names`, `idl_command`). An export of an interface another unit declares is described from that trait. A trait that is no interface, or one archived without these, is an ICE, not an empty description.
  2. **`C::Key` at `CtrClass<CFG>` was described unreduced.** `impl CtrSpec` is the factory's, and `logos-idl` stops before mono, whose demands the drain serves. Now the description asks `defer_factory_pending` of each of its types. The question records the demand, so the early drain runs inside the sema fixpoint. The description waits for the round that has the impl, as any use of an owed family does.
- **Tests.**
  - pass/idl_canon_ordered_map: a Logos program sends `OrderedMap<typeof(Pairs)>` commands, as documents through the dispatch, to a Canon container served as an object, and reads each reply document. The sequence covers insert, replace, find hit and miss, remove hit and miss, and size, then the handle read directly, then a foreign command (`None`). Values derived by hand.
  - pass/idl_describe_canon + tests/logos/idl/idl_describe_canon.desc (gate logos_09_idl_describe, which now reads two files):
    - the description of `export OrderedMap<typeof(Pairs)>`, with projections reduced (`u64`, `i64`);
    - a local interface whose result is a schema (key 2), in the same multi-round program;
    - its codes equal to the ones `make` writes.
  - Controls:
    - without the emission, the dispatch test does not compile (`Served<..>` does not implement `OrderedMap`; the command fields are `CtrClass<..>::Key`);
    - without the archived description, the gate fails (`1: []`);
    - without the factory question, the gate fails (`CtrClass<@hs_…>::Key`).
  - Two per-round resets I had added (the interface and schema tables) were reverted alone with the gate green, so they are not in the change.
  - Price: the emission costs +0.015% Ir on compiling pass/deem_derive_rel_source (callgrind, one build dir), and the module import nothing measurable.
- **The C++ side:** `logos-idl --cxx` refuses this export by name: ``@hs_…` as a type argument has no C++ mapping (D6.2)`. A `CtrClass<CFG>` has no C++ type until a binding names one (U4), which arrives with Memoria's implementation (I8).

## I5b as built

- **An owned string is a wire type.** `impl WritField for String` lives in logos.mem.string, where `String` is declared.
  - It is stored as a string, as `&str` is, and read back as a copy, so the value outlives the document. Precedent: serde's `String` beside `&'de str`.
  - A `str` column is `String` in `CtrSpec`: an associated type has no lifetime with which to borrow the document or the handle.
  - The C++ backend maps `String` to `std::string_view`, like `&str`. Both are a string on the wire.
- **Every ordered_map family with a `str` column implements `OrderedMap`.** The family's impl hands its handle `&str` (`k.as_str()`) and owns what the handle answers in bytes (`idl::owned_str`, `owned_old`). Two factory paths cover it:
  - the CoW maps (`emit_ordered_map_interface`), with a `str` key, a `str` value, or both: `find` via `contains_key` + `get_or`, and the replaced or removed value from `replace_and_return` / `remove_and_return`;
  - the `value unbounded` maps, the btfl bytes family (`emit_unbounded_map_interface`), whose `str` value has its own surface: `get(k, &mut out)`, then `insert` / `remove`, with the previous value read first.
- **A tuple key.** An unbounded map with a tuple key (`OrdRow`) gets the impl too: the key is read before it is written, so the read takes a clone, as a tuple is no Copy. The gate found this: pass/canon_alias_tuple_str_key and pass/memoria_ctr_unbounded_str_keys failed with "use of moved value: 'k'" until the clone. Such a map is served, but a tuple has no wire form, so its commands cannot be sent: the dispatch's `C::Key: WritField` bound refuses it at the use.
- **Not here:**
  - a `WritObjectData` value (`value unbounded` with `writ`): an object datum is not a document field;
  - the CoW row-key families (`{N}Raw` under a tuple-speaking handle).
- **Price:** not re-measured. Each family emits one impl of the same shape as I5's (+0.015% Ir).
- **Tests.**
  - pass/idl_canon_str_map covers four families over both paths: str→str and u64→str (unbounded), and str→u64 and u64→str (CoW). Each runs insert, replace (the old value answered), find hit and miss, remove, and size, as documents through the dispatch. Values derived by hand.
  - logos_09_idl_cxx: `Store::greet(String) -> String` from the C++ client (`greet hi ada`).
  - Controls, each reverted alone:
    - without `WritField for String`, the dispatch bound fails (E0277), and the C++ gate's IDL is refused ("`String` does not cross the wire");
    - without the unbounded emission, `Names` has no `OrderedMap`;
    - with the CoW emission limited to I5's fixed-width families, `Ids` has none;
    - without the backend's table row, `--cxx` refuses `logos.mem.string.String`.

## I6 as built

- **Tables.** `logos.mem.idl` (stdlib/mem/core/idl) holds one side's object tables, as Cap'n Proto's.
  - **`Exports`**, the export table.
    - An object's id: word 0 is its number in the table (from 1); words 1..3 are the session's nonce. The table checks all four words, so another session's id finds nothing.
    - Per object, the table keeps:
      - the object (`Rc<dyn Any>`);
      - its dispatcher (`Serve`, the interface's `I__serve` at the object's type);
      - the references counted to it.
    - Exporting the same Rc allocation again answers the same id and counts one more reference.
    - `resolve(&Ref)` answers the object behind a Ref passed back as an argument; the method downcasts it to its type.
  - **`Imports`**, the import table: the references received, per id.
    - `drop_ref` answers the count to release in one command, as Cap'n Proto's `Release { id, referenceCount }`.
  - **`call(table, id, cmd, h)`** sends a command:
    - The table is borrowed only to find the object, never while its method runs, so a method may export (`users() -> Ref<dyn Container<..>>`) or resolve through the same table.
    - A removed object is dropped after the borrow ends, so its Drop may use the table.
  - **Ownership.** A session's export table is `Rc<RefCell<Exports>>`. An object that exports or resolves holds it by `Weak`, so the table and its objects form no cycle.
  - **`close`**, the session's end, removes every object.
- **Release** is a command sent to the object itself (D7).
  - `pub schema Release : code(0x0009_0000_0000_0000) { #[default(1)] count: u64 = 0 }`: category COMMAND, variant 0.
  - A derived command code never has variant 0: an FNV of 0 (probability 2^-48) takes 1 (module_loader).
  - `release_cmd(h, count)` builds it, storing no count for 1, the default.
  - `reply_ref` reads the Ref a reply carries.
- **`I__serve`** is emitted beside `I__dispatch` for every `#[interface]`: `fn I__serve<P.., __O: I<P..>>(obj: &dyn Any, cmd, h) -> Option<WAny>`. It downcasts the object to `__O`, then calls the dispatcher; an object of another type is no command. This is the function pointer an export takes.
- **C++.**
  - `logos/idl/runtime.hpp` gains:
    - `release(ch, id, count)`, which sends the same document;
    - `Imports` (`note`, `received`, `release`);
    - `ErrCode::no_object`.
  - The gate server (tests/logos/idl/idl_cxx_kv.logos) replaces its fixed ids with an export table:
    - `idl_kv_bootstrap` hands out the store's id, as Cap'n Proto's bootstrap interface does;
    - `users()` exports the container;
    - `count(Ref<dyn Container<UsersCfg>>)` resolves the Ref the client passes back.
- **Two compiler defects found on the way, fixed in this row.**
  - **`impl dyn Tr` ignored a turbofish.** sema bound only what the arguments carried, so `d.downcast_ref::<T>()` (T in the result only) fell through to the vtable: "trait 'Any' has no method".
    - A file that imported the trait's package hid this, because the general probe then found the method.
    - The generated `I__serve` names `logos.lang.any.Any` by path only, so it failed.
    - Now the turbofish is bound before inference, as at every method call. `impl dyn Any { is, downcast_ref, downcast_mut }` added (Rust's).
  - **The BIR checker related an unsourced type parameter to every argument.**
    - The rule fits `collect<C: FromIterator<..>>`, where a bound relates C to the arguments.
    - With no bound at all (`export<I: ?Sized>(&mut self) -> Ref<I>`), the result's regions are the caller's choice (rustc: a fresh region variable). Tying them to the receiver refused `t.borrow_mut().export::<dyn A, _>(..)`: "temporary value dropped while borrowed". rustc 1.98 accepts the same program.
    - Now such a position takes nothing when no bound relates the parameter (`lir_view::bounds_relate_type_param`): no trait bound on it, and no bound anywhere mentioning it.
    - Any trait bound on it counts, because a bound's lifetime arguments are not in the L-IR: `T: WritField<'w>` cannot be told from `T: Default`. That is stricter than rustc.
    - An instance loses its type parameters, so mono carries the answer as a `!T` entry of FN_BOUND_RETS.
    - The gate found the first cut, which read bounds off the instance (there are none there). It admitted six refusals: fail/collect_refs_keeps_loan_e0502, collect_adapter_refs_keep_loan_e0502, collect_str_split_refs_keep_loan_e0502, adapter_instance_caller_region_still_checked_fail, schema_seq_elem_outlives_writ_fail and schema_nested_view_outlives_writ_fail. All are refused again.
- **Tests.**
  - pass/idl_ref_tables: a bank and its accounts, as two objects.
    - It covers: `open` exports and answers a Ref; `balance` takes the Ref back; a forged number and a forged nonce; NoObject and NoCommand; a double export, then `Release { count: 2 }`; the default count; drop on the last release; `close`.
    - Values derived by hand.
  - logos_09_idl_cxx: the same from the C++ client:
    - bootstrap;
    - `count` with the Ref passed back;
    - a second `users` (same id), then one `Imports::release` of both;
    - the container gone afterwards (`no_object`).
  - pass/dyn_inherent_turbofish and pass/bc_unrelated_tp_result: the two defects.
  - Controls, each reverted alone:
    - no turbofish bind, or no unrelated-parameter rule: the defect returns;
    - no `__serve`;
    - `call` ignoring Release;
    - no export dedupe;
    - `close` keeping its objects;
    - the nonce unchecked;
    - the C++ `release` dropping its count.

    Each is red in the test that covers it.

## I7 as built

- **A pipeline is a document** (logos.mem.idl):
  - `Pipeline { steps: WSeq<Step> }`, code CAT_COMMAND | 1;
  - `Step { cmd: WAny, #[default(-1)] on: i64, to: Option<Ref<dyn Any>>, promises: Option<WSeq<i64>> }`, code | 2.

  Variants 0..15 belong to the runtime (Release = 0); a derived command code whose variant falls there takes 16 more.
- **A step:**
  - Its target is `to`, or, when `on` is a step index, the Ref that step answered (a promise).
  - `promises` are pairs (field key, step index): the command's field takes that step's value, so a promised field need not be written. The server builds each step's command in the reply document: the template's fields deep-copied (`compactify`), then the promised keys set.
- **`call` runs a pipeline sent to any id** (the document names its targets). `run_pipeline` sends each step through `call`, so a step may itself release or export.
- **The reply is the last step's value.**
  - The first failing step ends the run with its error: NoObject / NoCommand, or the new `CallError::BadPipeline`. BadPipeline covers a step or promise not yet run, a target whose value is no Ref, a promised key ≥ 52, and a command that is no schema document.
  - Steps that ran keep their effects, as in Cap'n Proto: no transaction.
  - `CallError` gained a variant: ABI break, 0.171.0.
- **C++** (`--cxx`, D7's fluent builder):
  - `logos::idl::Pipeline` (`make`, `doc`, `add`, `run`), `Promise<T>` (a step index), `Arg<T>` (a value, or a Promise of one), `Target`, and `ErrCode::bad_pipeline`.
  - Every client class has a nested `Pipe`, built over an id or a `Promise<Ref<I>>`, with the same methods. Each takes `Arg<T>`, appends its command (built in the pipeline's own document), and answers `Promise<R>`.
  - `run(ch, last)` sends the pipeline in one round trip and reads the last step's value as `R`. A promise that is not the last step is refused locally, before anything is sent.
- **Tests.**
  - pass/idl_pipeline covers:
    - `a = bank.open(10); a.deposit(5); bank.balance(a)` as three calls and as one pipeline: both give 15;
    - a promise replacing a written field;
    - a forward target, a forward promise, and a target that is no Ref (all BadPipeline);
    - a failing step (NoObject).

    Values derived by hand.
  - logos_09_idl_cxx runs `c = store.users(); c.upsert(2, "bob"); store.count(c)` from C++ as one pipeline (1 round trip, 3 steps), then as three calls; each adds one upsert. An early promise is refused.
  - Controls:
    - `call` not running pipelines;
    - promises not substituted;
    - a promised target ignored;
    - the C++ builder dropping argument promises.

    Each turns pass/idl_pipeline or the C++ gate red.
- **Not here:**
  - I7b (JIT of a pipeline document);
  - per-step results in the reply;
  - the step index of a failure;
  - channels in a pipelined call;
  - typing the chain in `logos-idl`'s sema. The C++ builder types it through the generated classes: `Pipe` over `Promise<Ref<I>>` takes only I's methods.

## Open

- **U1. Writ integration in Logos.** Which native document capabilities the IDL needs beyond ADR 0011 schemas (non-TOM backings, open maps, defaults, document literals typed by schema), and what of the earlier deferred work applies. Row I0. Answered by ADR 0065 (rows W1–W6); more than 52 fields is deferred.
- **U2.** May an IDL file define metaprograms, or only call those of its imports?
- **U3.** RESOLVED (I1): `#[interface] trait`, as tarpc's `#[tarpc::service] trait`. The refusals the keyword form was for are made on the attribute. Previously: `interface` as an item keyword, or `#[hrpc_interface] trait`. The trait form keeps the grammar and lets an interface be implemented locally (mocks, in-process); the keyword form lets the compiler refuse what a trait allows (default bodies, method generics).
- **U4.** PARTLY RESOLVED (I4): the stdlib's wire types map by a table built into the backend; a user type is a schema of the description (a view class) or a tag. Open: where a binding to a foreign template (`memoria::Container`) is declared — an attribute on the Logos type first (I5/I8). Previously: attributes on the Logos types, or a binding file per target language.
