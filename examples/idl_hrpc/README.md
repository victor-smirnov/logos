# IDL over HRPC: a Logos server, a C++ client, two processes

This demo is ADR 0064 end to end. One Logos file is both the interface description and the server. A C++ program uses the interface through a header that `logos-idl` generates from that file, and talks to the server over an HRPC session on TCP.

```
examples/idl_hrpc/run.sh            # builds into build/examples/idl_hrpc, then runs
```

## Files

| file | what it is |
|---|---|
| `bank.logos` | The IDL and the server: `#[interface]` traits `Bank` and `Account`, their implementations, and the C entries the host calls (`demo_serve`, `demo_bootstrap`, `demo_end_session`). |
| `server.cpp` | The host process. It accepts a TCP connection, runs an HRPC session on it, and hands each command document to `demo_serve`. |
| `client.cpp` | The client process. It uses only the generated `bank.hpp` and `transport.hpp`; no Logos code is linked in. |
| `transport.hpp` | How an IDL command travels in an HRPC message (one endpoint), shared by both sides. |
| `run.sh` | Generates, compiles, links, starts the server and runs the client. |
| `expected.txt` | The output, pinned by lt `logos_09_idl_hrpc_demo`. The values are derived by hand in `client.cpp`. |

After a run, `build/examples/idl_hrpc/bank.hpp` holds the generated header.

## What happens

1. `logosc --emit-idl --cxx bank.logos -o bank.hpp` writes one C++ class per exported interface (`demo::Bank`, `demo::Account`), with one method per command. Only the interfaces named by `export Bank;` / `export Account;` are described. `logos-idl` refuses a file that exports nothing.
2. `logosc bank.logos -o bank.o` compiles the same file as the server. `#[interface]` makes every method a command schema (`Bank__open { start }`, ...) with a dispatcher and a `Bank__serve` the export table calls.
3. The client calls `bank.open(100)`. This builds the `Bank__open` document, and `HrpcChannel` sends its image together with the bank's id. On the server, `demo_serve` runs `logos.mem.idl::call`: it finds the object in the export table, dispatches the command and writes the reply document. The reply carries a `Ref<dyn Account>`, the id of a newly exported object.
4. Refs work in both directions:
   - the client wraps a Ref in `demo::Account` and calls it;
   - it passes Refs back as arguments (`transfer(a, b, 70)`), and the server resolves them to its own objects.
5. A pipeline (`logos::idl::Pipeline`, nested `Pipe` classes) sends `c = bank.open(5); c.deposit(10); bank.transfer(c, alice, 15)` in one round trip. Steps 2 and 3 use step 1's Ref, which never reaches the client.
6. `release(ch, bob.id())` drops the last reference to bob: the server drops the account, and its money leaves the bank's total. A later call to bob answers `no_object`.
7. When the client closes the session, the server releases everything still held. Cap'n Proto does the same on a disconnect. The next session gets a new bank under a new nonce, so ids from an old session name nothing.

## Output

```
bank            object 1
open            alice = object 2, bob = object 3
alice.deposit   150
transfer 70     done
transfer 1000   refused
balances        alice 80 bob 90
bank.total      170
pipeline        3 steps, 1 round trip, transfer done
alice.balance   95
bank.total      185
release bob     bank.total 95
bob.balance     no_object
round trips     14
    server: listening on 127.0.0.1:PORT
    server: session 1 open
    server: session 1 closed holding 3 object(s); all released
```

## Limits

- One session at a time, and one export table for the whole server process.
- The host is C++: there is no Logos HRPC session yet.
- Commands and replies travel as byte images inside HRPC's own documents. That costs one copy each way.
- The client's `Imports` bookkeeping (`logos::idl::Imports`) is not used here: every Ref arrives once.
