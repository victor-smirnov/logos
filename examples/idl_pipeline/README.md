# Pipelining: a chain of calls in one round trip

This demo shows ADR 0064 D7 end to end. A C++ client walks a social graph held by a Logos server in another process, over an HRPC session on TCP. It does each walk twice: call by call, then as one pipeline.

```
examples/idl_pipeline/run.sh            # builds into build/examples/idl_pipeline, then runs
DELAY_US=10000 examples/idl_pipeline/run.sh   # a slower network: 10 ms per round trip
```

## The idea

Every call that answers a person answers a `Ref<dyn Person>`, a reference to an object on the server. A walk through the graph is therefore a chain where each call's target is the previous call's result:

```
graph.person("alice").friend(0).friend(1).friend(0).name()
```

Call by call, every link is a round trip, and every intermediate Ref travels to the client only to be sent back. A pipeline is one document holding all the steps. A step's target, or any of its arguments, can be a `Promise`: the index of an earlier step. The server runs the steps in order, resolves each promise to that step's result, and returns only the last value. The intermediate Refs never leave the server.

```cpp
auto pl = Pipeline::make().value();
auto p  = Graph::Pipe(pl, g.id()).person("alice").value();   // Promise<Ref<Person>>
p = Person::Pipe(pl, p).friend_(0).value();
p = Person::Pipe(pl, p).friend_(1).value();
p = Person::Pipe(pl, p).friend_(0).value();
auto n = Person::Pipe(pl, p).name().value();                 // Promise<std::string_view>
auto r = pl.run(ch, n);                                      // one round trip; **r == "erin"
```

`logos-idl` generates the `Pipe` classes next to the ordinary client classes. A `Pipe` built over a `Promise<Ref<Person>>` offers only `Person`'s methods, so C++ type-checks the chain.

## Files

| file | what it is |
|---|---|
| `graph.logos` | The IDL and the server: `#[interface]` traits `Graph` and `Person`, their implementations, and the C entries the host calls. |
| `client.cpp` | The client: builds the graph in one pipeline, runs two walks both ways, and shows a failing step. It links no Logos code, only the generated `graph.hpp`. |
| `run.sh` | Generates, compiles, links, starts the server and runs the client. |
| `expected.txt` | The output without times, pinned by lt `logos_09_idl_pipeline_demo`. The values are derived by hand in `client.cpp`. |

The host process, the transport and the channel are shared with [the HRPC demo](../idl_hrpc/README.md): `server.cpp` and `transport.hpp`. The server's optional third argument, `DELAY_US`, adds that much latency to every round trip. It stands in for a network on the loopback; `run.sh` passes 2000 (2 ms) by default.

## Output

With the default 2 ms per round trip:

```
graph           object 1
build           6 people, 8 friendships: 15 steps, 1 round trip, 2.6 ms
calls           alice.friend(0).friend(1).friend(0).name() = erin: 5 round trips, 11.2 ms
pipeline        alice.friend(0).friend(1).friend(0).name() = erin: 1 round trip, 2.3 ms
calls           6 hops from alice, age = 23: 8 round trips, 17.7 ms
pipeline        6 hops from alice, age = 23: 1 round trip, 2.3 ms
failing step    no_object; the graph keeps gina: 7 people
not the last    bad_pipeline, 0 round trips
round trips     18
    server: listening on 127.0.0.1:31298
    server: session 1 open
    server: session 1 closed holding 8 object(s); all released
```

- **build.** Six `add`s and eight `befriend`s in one pipeline. Each `befriend` targets one `add`'s promise and takes another's as its argument.
- **calls / pipeline.** The same walk both ways gives the same answer. The time falls from one latency per link to one latency in all.
- **failing step.** `person("nobody")` answers a Ref that names nothing, so the next step fails with `no_object` and the run ends there. The step before it (`add("gina")`) keeps its effect: a pipeline is not a transaction, as in Cap'n Proto.
- **not the last.** A pipeline is run for its last step's value. Asking for another step's value is refused locally, before anything is sent.

## Limits

- The server interprets the pipeline: each step goes through the same dispatch as a single call. Compiling a pipeline into direct calls is ADR 0064 I7b.
- The reply carries only the last step's value. Neither the intermediate values nor the index of a failing step come back.
- `logos-idl` does not type the chain itself. The generated C++ classes do.
