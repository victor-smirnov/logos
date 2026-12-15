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
| I1 | `interface` (or trait form, U3) declarations through sema: methods, `#[command]`, `In`/`Out`, `Ref<I>` | pass/idl_interface_decl; refusals: method generics outside D5, a `#[command]` whose fields disagree with the parameters |
| I2 | Method → command schema derivation; command codes from the instantiation name | the derived schema of a method equals the hand-written one |
| I3 | `logos-idl` driver: parse/sema/mono/metaprog over an IDL file, `export` instantiations, description document out | the document of a small store/snapshot/container IDL equals the expected one |
| I4 | C++ backend: template mapping, schema view classes, client stubs | generated C++ compiles and round-trips commands against a Logos in-process server |
| I5 | Canon implements the container interface (D4) | a Logos program calls `Container<C>` commands on a Canon container |
| I6 | `Ref<I>` export/import tables, release | two objects, a ref passed back as an argument |
| I7 | Pipelining documents (D7) | a three-step chain, one round trip, the result equal to three sequential calls |
| I7b | JIT of a pipeline document: compiled form equal to the interpreted one (results), measured against it (time) | the I7 chain compiled; the low level of the Query Engine plan |
| I8 | Differential gate: the same command stream against Canon and Memoria/C++ | identical result documents |
| I9 | Java (or another erased-generics) backend | per-instantiation classes behind an interface |

## Open

- **U1. Writ integration in Logos.** Which native document capabilities the IDL needs beyond ADR 0011 schemas (non-TOM backings, open maps, defaults, document literals typed by schema), and what of the earlier deferred work applies. Row I0. Answered by ADR 0065 (rows W1–W6); more than 52 fields is deferred.
- **U2.** May an IDL file define metaprograms, or only call those of its imports?
- **U3.** `interface` as an item keyword, or `#[hrpc_interface] trait`. The trait form keeps the grammar and lets an interface be implemented locally (mocks, in-process); the keyword form lets the compiler refuse what a trait allows (default bodies, method generics).
- **U4.** Where the target mapping lives: attributes on the Logos types, or a binding file per target language.
