# Structured data over IDL: schemas, two processes, two versions

This demo is ADR 0064 over ADR 0065. A C++ client and a Logos library server exchange structured data over an HRPC session on TCP. A second client, generated from the previous version of the IDL, then runs against the same server.

```
examples/idl_schemas/run.sh            # builds into build/examples/idl_schemas, then runs
```

## How structured data is described

In this IDL, structured data is a **schema**. A schema is a Writ document: a tiny map tagged with the schema's 64-bit code, with each field under a numeric key.

```rust
pub schema Book : code(0x0d0c_0000_0000_0002) {
    title: &str = 0,                 // required
    authors: WSeq<&str> = 1,         // a sequence
    published: Date = 2,             // a nested schema
    isbn: Option<&str> = 3,          // optional: absent is None
    #[default(1)] copies: i64 = 4,   // absent reads as 1; 1 is never written
    #[retired] shelf: i64 = 5,       // removed in v2: the key stays taken
    subtitle: Option<&str> = 6,      // new in v2
}
```

- **Keys, not names, are on the wire.** Renaming a field changes nothing on the wire.
- **Required fields.** A field is required unless it is an `Option`, has a `#[default]`, or is retired. A document is read as a `Book` only if it carries `Book`'s code and every required field.
- **Field types:**
  - scalars of every width, `bool`, `f32`/`f64`;
  - `&str` and `String`, bytes (`&[u8]`);
  - nested schemas;
  - `WSeq<T>`;
  - `WDict<V>` (string keys);
  - `Option<T>`;
  - `Ref<dyn I>`, a reference to a remote object;
  - `WAny`, any Writ value.

  Plain Logos `struct`s and `enum`s are not wire types; whatever travels is a schema.
- **The C++ side.** `logos-idl --cxx` generates a view class for each schema:
  - `make(doc)` creates one;
  - `view(obj)` checks the code and the required fields;
  - typed `set_*` and accessors, with an absent field reading as its `#[default]`.

  The mapping is `Option` → `std::optional`, `WSeq` → `logos::idl::Seq`, `WDict` → `logos::idl::Dict`. A nested schema maps to its own view class.

## Files

| file | what it is |
|---|---|
| `library.logos` | IDL version 2 and the server: the schemas `Date`, `Book`, `Query`, `Stats`, the interface `Library`, and its implementation. The server keeps plain Logos records and converts at the boundary. |
| `library_v1.logos` | IDL version 1, description only. The old client is generated from it. |
| `client.cpp` | The v2 client: adds books, reads one back, searches with partial queries, reads statistics. |
| `client_v1.cpp` | The v1 client, run second against the same server and catalog. |
| `show.hpp` | Printing shared by both clients, including which keys a document actually carries. |
| `run.sh` | Generates both headers, compiles, links, and runs the server for two sessions: the v2 client, then the v1 client. |
| `expected.txt` | The output, pinned by lt `logos_09_idl_schemas_demo`. The values are derived by hand in the clients. |

As in [the pipelining demo](../idl_pipeline/README.md), the host process and the transport come from [the HRPC demo](../idl_hrpc/README.md).

## Output

```
add             ids 0 1 2 3
get 1
  title         Good Omens
  subtitle      The Nice and Accurate Prophecies of Agnes Nutter, Witch
  authors       Terry Pratchett, Neil Gaiman
  published     1990-05
  isbn          (none)
  copies        1
  on the wire   keys 0 1 2 6
get 9           none
search author   Good Omens, Small Gods
search 1991+ 1  Small Gods
search 'ever'   Neverwhere
stats           4 books, 7 copies; Pratchett 2, Gaiman 2, Herbert 1
view partial    not a Book (a required field is missing)
round trips     10
v1 add          id 4, sent keys 0 1 2 5
v1 get 4        Mort (1987-11), shelf (none)
v1 get 1        Good Omens, keys 0 1 2 6 (6 is v2's subtitle)
v1 search       Good Omens, Small Gods, Mort
v1 stats        5 books
```

- **get 1.** Good Omens has no ISBN and one copy, the default, so neither is on the wire: its document carries keys 0, 1, 2 and 6. `copies()` still reads 1.
- **search.** `Query` is a schema in which every field may be left out. `limit` defaults to 10, so `search 1991+ 1` sets it to 1 and gets one of the two matches.
- **stats.** The reply carries a `WDict<i64>` of books per author.
- **view partial.** A document holding only a title is not a `Book`.
- **The v1 client.** Every difference between the versions is compatible, because fields pair by key:
  - it writes `shelf` (key 5), which v2 retired, so the server never reads it and never returns it;
  - it reads v2 books that carry `subtitle` (key 6): the key is on the wire, and v1's class has no accessor for it;
  - its queries never give `title_has`, which is an `Option` in v2.

## Evolution rules (ADR 0065 W6)

Compatible changes:
- add an `Option` field, or a field with a `#[default]`, on a new key;
- retire a field that is not required;
- rename a field.

Incompatible changes:
- reuse a key with another type;
- make an optional field required;
- add a required field without a default;
- remove a required field.

`logosc --abi-diff` checks schemas against the checked-in ABI baseline, and an incompatible change is a breaking change.

## Limits

- `schema enum`, a closed union of schemas told apart by code, exists in Logos but has no C++ mapping yet. It cannot be a method's argument or result.
- A schema has at most 52 keys (0..51).
- The schema check at session start that ADR 0065 describes is not wired into this host, so nothing refuses an incompatible client before its first command.
