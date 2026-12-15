# ADR 0051: one token pool for the build: lforge a jobserver, logosc its client

Status: DRAFT. User: «ок, тогда сделаем jobserver в lforge. а на уровне logosc повторяем то, что сделано в rustc, с учетом наличия групп модулей у нас.», then «mod у нас нет, опираемся на свои механизмы», then «И, да, сразу добавим соотвествующий функционал (jobserver) в lforge. Хотя я пока что не очень понимаю, как lforge будет взаимодействовать с logosc, если последний будет распараллеливать шарды сам. Разве что ему можно будет передать идентификацию шарда, над которым инстансу logosc нужно будет работать.» R0 is this text. The language, the archives and run results do not change. Open questions resolve as rustc/cargo does. "As rustc" means rustc's scheduling, the jobserver protocol and its token accounting. It does not mean rustc's structures: where rustc leans on `mod`, this ADR names the Logos mechanism it uses instead (D9).

## Problem

User: «распараллеливание по модулям начнет конфликтовать с распараллеливанием по шардам».

Each `logosc --emit-module` sizes its thread pools alone. `emit_workers()` (compile_pipeline.cpp) is half the hardware threads, or `LOGOS_EMIT_WORKERS`. That one number sizes:
- the codegen units' pool: `lower_codegen_units` and the two `on_pool` rounds of `finish_codegen_units` (ADR 0049 R1);
- the borrow-check pool (`set_borrow_check_workers(emit_workers())` in emit_module.cpp, ADR 0049 R4).

Nothing outside the process sees those threads. So oversubscription is by construction:
- **ninja (stdlib):** ninja runs up to `-j` edges (default: CPUs + 2 = 34 here). Each stdlib compile edge then runs 16 threads. Today the layers are a chain, so few edges overlap. After ADR 0050, mem-bt ∥ mem-wql ∥ lcm-rt is 3 × 16 threads, plus ninja's C++ edges, on 32 hardware threads.
- **ADR 0049 R3's detached codegen child** (P4) is outside every count. ninja sees the compile edge exit, starts another edge in that slot, and the child goes on running up to 16 threads.
- **lforge:** `build_lib` (builder.logos) spawns every stale file's `logosc --only-file` at once, with no cap. Each of those compiles still sets the borrow-check pool to `emit_workers()`, so 50 stale files can mean 50 × 16 threads. Targets build one at a time in topological order (cmd.logos `cmd_build_selected`). Tests use `run_jobs` (proc.logos): waves of `LFORGE_JOBS` (default 8), with no wait-for-any.

## Facts (sources)

**The protocol** (GNU make manual, "POSIX Jobserver" and "Job Slots"):
- The server pre-loads a pipe with one single-byte token per job slot beyond the one each client implicitly holds.
- A client finds the pool in `MAKEFLAGS` as `--jobserver-auth=fifo:PATH` (a named pipe, the default since make 4.4) or `--jobserver-auth=R,W` (inherited fds; negative means disabled).
- The read side stays blocking. A client writes back the same byte it read, writes back every token even on error, and installs signal handlers for that.
- System make is 4.3, which serves the pipe style only.

**The `jobserver` crate** (rust-lang/jobserver-rs, 0.1.35; `src/lib.rs`, `src/unix.rs`):
- `from_env_ext` reads `CARGO_MAKEFLAGS`, then `MAKEFLAGS`, then `MFLAGS`, and takes the first that is set. In it, it looks for `--jobserver-auth=`, with `--jobserver-fds=` as the fallback; the last one wins.
- `fifo:PATH` is opened by path, read-write (two handles), so that the open does not block. `R,W` uses the inherited fds.
- `Client::new(limit)` makes an anonymous `pipe2(O_CLOEXEC)` and writes `limit` `|` bytes.
- `configure` clears `FD_CLOEXEC` in `pre_exec` (pipes only) and sets `CARGO_MAKEFLAGS`; `configure_make` also sets `MAKEFLAGS`/`MFLAGS`.
- `into_helper_thread` + `request_token` acquires asynchronously; on unix the blocked read is interrupted with SIGUSR1.
- Caveat stated by the crate: it "makes no attempt to release tokens back to a jobserver on abnormal exit"; a killed holder leaves the pool short.

**rustc** (rust-lang/rust master):
- `rustc_interface/src/interface.rs`: the jobserver is initialised "as early as possible", with `limit` = the configured parallelism.
- A bad inherited jobserver is a **warning**, with the note "the build environment is likely misconfigured". It is never an error.
- `rustc_data_structures/src/jobserver.rs` `initialize`:
  - `Client::from_env_ext(true)`, else `Client::new(limit)` plus `acquire_raw()`: "the single token that is always held by the rustc process".
  - The benign misses (`NoEnvVar`, `NoJobserver`, `NegativeFd`, `Unsupported`) fall back silently.
- `Proxy`: `used` starts at 1 ("the main thread is actively doing work"). `acquire_thread` takes the held token if `used == 0`, else requests one and waits. `release_thread` hands the token to a waiter first, and "makes sure that the last token is never actually released".
- **Backend** (`rustc_codegen_ssa/src/back/write.rs`, `start_executing_work`): "The compiler process always holds one `Token`"; "any additional `Tokens` have to be requested from the `Jobserver`".
  - A coordinator gets tokens from a helper thread (`Message::Token`). It starts a worker only while `running_with_own_token < tokens.len()`.
  - `MainThreadState::{Idle, Codegenning, Lending}`: when the main thread is idle, it lends the implicit token to an LLVM worker.
  - The coordinator calls `tokens.truncate(running_with_own_token)` before it blocks, "relinquish accidentally acquired extra tokens".
  - ThinLTO work has its own loop, with "subtract 1 for the implicit token".
- **Frontend** (`rustc_interface/src/util.rs`, `run_in_thread_pool_with_globals`): the `-Z threads` pool calls `acquire_thread_handler(proxy.acquire_thread)` / `release_thread_handler(proxy.release_thread)`, so a blocked or idle rayon thread gives its token back.
- `rustc_session/src/session.rs` `codegen_units`: 16 by default, 256 under incremental. "a high number here doesn't mean that we'll be spawning a large number of threads … global rate limiting through the `jobserver` crate". **The unit count never depends on tokens.**

**cargo** (crate source cargo 0.100.0 from crates.io, re-checked in R1: `src/compiler/build_runner/mod.rs` `BuildRunner::new`; `src/compiler/job_queue/mod.rs` `has_extra_tokens`, `Message::Token`, `tokens.truncate`; `src/compiler/mod.rs` `inherit_jobserver`; plus the quoted docs):
- `-j` defaults to the logical CPUs (cargo-build docs).
- With no inherited jobserver, cargo makes `Client::new(jobs)` and `acquire_raw()`s one token for itself, so `jobs − 1` tokens sit in the pipe: "we create it with `n` tokens, but immediately acquire one, because one token is ourself, a running process".
- It runs one job on its implicit token and acquires one per extra job ("each job after the first needs to request a token"; `has_extra_tokens`: `active.len() < tokens.len() + 1`). A job's token goes back when the job's process exits (`tokens.truncate(active.len() - 1)`). A helper thread receives the tokens as `Message::Token`.
- The job queue's module docs: the jobserver "also manages the allocation of tokens to rustc beyond the implicit token each rustc owns (i.e., the ones used for parallel LLVM work and parallel rustc threads)".
- Each rustc gets the client through `configure` (`CARGO_MAKEFLAGS`). The docs say "`CARGO_MAKEFLAGS` — parameters needed for Cargo's jobserver"; cargo does not set `MAKEFLAGS`.
- **Pipelining:** rustc with `--json=artifacts` prints an artifact notification once `.rmeta` is written. cargo then starts the dependents while the same rustc process, which still holds its token, goes on to codegen. Nothing forks.

**ninja and CMake:**
- The system ninja is **1.11.1: neither client nor server.** It ignores `MAKEFLAGS`, passes the environment and inherited fds through to the edges, and counts only its own `-j`.
- The ninja manual: "Since version 1.13 … Ninja builds can follow the GNU Make jobserver client protocol":
  - POSIX `fifo:` only; a pipe-style jobserver gets a warning and is ignored;
  - off with an explicit `-j`;
  - the manual documents no server mode.
- CMake is 3.28.3. `add_custom_command(JOB_SERVER_AWARE)` (3.28) adds make's `+` prefix for the Makefile generators and "is silently ignored by other generators".
- `JOB_POOL` (3.15, Ninja only) caps edges, not threads.

**Our structures:**
- `on_pool` (compile_pipeline.hpp) starts `min(workers, n)` threads at once. Each takes indices from an atomic counter, and results are stored by index, so the output never depends on which thread ran what (ADR 0049 D2, R4).
- `pipeline_detach` (emit_module.cpp) forks only when `/proc/self/task` holds one thread. Otherwise it finishes in-process.
- **lforge cannot serve the stdlib build:** lforge is Logos, linked against the stdlib, and `tools/*` builds last.

## How lforge and logosc interact

lforge never learns about units, shards or borrow-check bodies. It owns a count, and logosc spends it.

1. **lforge makes the pool.** At startup it creates a fifo and writes N − 1 one-byte tokens into it. N = `-j`, and lforge itself is the N-th, its implicit token. It puts `LFORGE_MAKEFLAGS=--jobserver-auth=fifo:<path>` into the environment of every child it starts.
2. **lforge spends tokens on processes.** Before it starts a second, third, … logosc, it takes one byte from the fifo; the first child runs on lforge's own implicit slot. When a child is reaped, lforge writes its byte back.
   - While N processes run, the fifo is empty and lforge waits. That wait is one `poll` over the fifo and the children's exits (a pidfd per child), never a blocking `read`.
   - The reason is a deadlock. Suppose lforge blocks in `read` while every token is held by children that have exited but are not yet reaped. Their bytes come back only at reap, which lforge cannot reach while it blocks, so nobody writes and the build hangs.
   - logosc's fifo + eventfd wait (D3) has the same shape.
3. **That byte is the child's implicit token.** A logosc always has one thread working: its main thread, which runs the front end. It never asks for that one.
4. **logosc spends tokens on threads.** When it reaches a parallel round (the 16 codegen units, the borrow-check bodies), the main thread starts working on the first item at once.
   - For each other thread it wants, logosc reads one byte from the same fifo. A thread starts when its byte arrives.
   - When a thread finds no work left, it writes its byte back and ends.
   - So with an empty fifo a logosc runs all 16 units on its main thread: slower, never wrong. The archive is byte-identical either way (D4).
   - Bytes another logosc gives back go to whoever reads next: lforge for a new process, or any logosc for a thread. The machine stays at N working threads without anyone knowing who is on it.
5. **A crash.** A logosc that dies normally or by SIGINT/SIGTERM writes back every byte it holds (handlers, as the make manual asks). One killed by SIGKILL or a crash cannot: its extra bytes are lost, and the pool runs short. The child's implicit token is not lost, because lforge writes that back when it reaps the child.
   - The build then fails anyway, and lforge starts nothing new.
   - When no child is running, lforge knows that every byte but its own must be in the fifo, so it tops the fifo up to N − 1 (D6).
   - Nothing can deadlock on a short pool: every process holds its implicit token, so it can always finish its work alone.

**Considered and not taken now: lforge hands each logosc a shard to work on** (User's alternative). It is distributed ThinLTO, as with clang `-flto=thin -fthinlto-index=` and Bazel's per-shard backend actions.
- **Shape:**
  - phase 1, one process: front end, mlir_gen, the ThinLTO prelink and the summaries for the whole module, written as one bitcode file per unit plus the combined index and the import lists;
  - phase 2, one process per unit: read the index, import from the other units' bitcode, then the backend and the object;
  - lforge schedules the phase-2 processes as ordinary jobs.
- **What our code already has:** the split point. ADR 0049 R3 cut `emit_codegen_units` into `lower_codegen_units` (in-memory bitcode with summaries) and `finish_codegen_units` (index, import, backend). Phase 2 needs only LLVM bitcode and the index, not sema/mono state. So nothing of the front end is serialised.
- **Cost:**
  - phase 1 writes 16 bitcode files and the index;
  - each phase-2 process starts LLVM and parses its unit, plus the bitcode of every unit it imports from;
  - 16 process starts per module, and temp files: ADR 0049 R1 chose in-memory bitcode, never temp files read back.
- **Gain:** a unit becomes a job that could be cached or sent to another machine. Neither is in scope (ADR 0049).
- **It does not solve the problem.** The borrow-check pool (ADR 0049 R4) runs in phase 1, inside the front end, so it still needs a token count. And phase 2's parallelism is already bounded by the jobserver. A shard id moves the pool from logosc into lforge without removing the need for one.
- **rustc does not do it:**
  - rustc's ThinLTO runs in-process (`back/lto.rs`, `back/write.rs`), and cargo's job is the crate;
  - the jobserver gives the global bound with no new artifacts, and the units' import/backend reads shared in-memory modules;
  - rustc's per-CGU query state (incremental) lives in one process;
  - distributed ThinLTO is a linker/build-system feature (clang + Bazel), not a cargo one.
- **What we already do in this direction:** lforge's per-file mode is a shard id at file granularity. `--only-file` (`apply_only_file_filter`) runs the whole front end and codegens one file's bodies, so the front end is repeated once per file. That is the cost the two-phase split exists to avoid.

## Decision

**D1. One pool, N tokens, every working thread holds one.** A process holds its implicit token while it runs. Every extra thread that works holds an acquired token, and an idle thread holds none. N = `-j`. Total working threads ≤ N, plus the build tool's own thread.

**D2. logosc is a client, as rustc.**
- At startup it reads `LFORGE_MAKEFLAGS`, `MAKEFLAGS`, `MFLAGS`, in that order (the crate's order, with lforge's name where cargo has `CARGO_MAKEFLAGS`). It accepts `--jobserver-auth=fifo:PATH`, `--jobserver-auth=R,W` and `--jobserver-fds=R,W`; the last occurrence wins.
- A malformed auth, or fds that are not pipes, is a warning with rustc's note. Benign misses are silent.
- Without a jobserver, logosc makes a private pipe of `emit_workers()` tokens and takes one (rustc's `Client::new(limit)` + `acquire_raw`), so the single-process behaviour is today's.
- A fifo is opened `O_RDWR | O_CLOEXEC`. Each token keeps the byte that was read.

**D3. The pools: `on_pool` is rustc's coordinator, and the borrow check is its frontend pool.**
- The calling thread runs on the implicit token. An acquirer `poll`s the jobserver fd and an eventfd: we use no helper thread with SIGUSR1, because ADR 0049 R3's fork needs a single thread.
- Each token that arrives while indices remain starts a worker, up to `workers − 1`. A worker that finds the queue empty writes its token back (`tokens.truncate`).
- When `on_pool` returns, the acquirer has been woken and joined, and every extra token is back. Between rounds the process holds only its implicit token.
- The codegen units' three rounds and the borrow check's body round all go through this one `on_pool`.
- `LOGOS_EMIT_WORKERS` / `emit_workers()` stays as a per-process ceiling, like rustc's configured limit. Under an inherited jobserver the default ceiling is the unit or body count, not the hardware-half knee: the pool is the bound. R7 measures it.
- `LOGOS_MLIR_THREADS` (off by default) stays outside the pool, as a debug knob.

**D4. Tokens never reach the output.** A token decides only when an index runs and on which thread. N (units), the partition, the import lists, the member order and the diagnostics order are functions of the source and the options (ADR 0049 D2, R4). The W=1 ≡ W=N identity becomes 1 token ≡ K tokens ≡ no jobserver. Precondition: the `layout::end_gen_round()` / `declines()` race ADR 0049 R4 found in its R1 pool is fixed first. Varied token timing is exactly what would expose it.

**D5. The pipeline has two forms. The token travels across the fork; the implicit token never does.**
- **(a) Under lforge, as cargo:**
  - no fork: `--pipeline <meta> --notify` prints one line, `logosc: artifact metadata <path>`, on stdout once the metadata archive is in place;
  - lforge starts the dependents, and the same process, still on its implicit token, finishes codegen;
  - `--wait-archive` is not used.
- **(b) Under ninja** (the CMake stdlib), R3's fork and waiter stay:
  - before `pipeline_detach`, the parent makes one non-blocking acquire. If no token is free, it finishes in-process: the machine is full, so detaching would buy nothing, and the bytes are the same (ADR 0049 R3 identity gate).
  - with a token, it forks. The child holds that token as its base (the fd survives the fork; `O_CLOEXEC` matters only at exec) and requests extras under D3.
  - the parent `_exit`s, and the build tool takes back the parent's slot.
  - the child writes back its base and its extras on exit, and from its SIGINT/SIGTERM/SIGHUP handlers.
- **(c) The `--wait-archive` edge** gives up its implicit token while it blocks on the flock and takes one back before it exits. The crate documents `release_raw` as able "to relinquish a process's implicit token temporarily which is then re-acquired later". So a waiting member costs no slot, and the count stays balanced.

**D6. lforge is the server, as cargo.**
- **The pool:**
  - `-j N` / `LFORGE_JOBS`, default the logical CPUs (cargo's default, which replaces the test pool's 8);
  - lforge inherits a jobserver if one is set (the same parse as D2);
  - otherwise it makes a fifo `.lforge/<profile>/jobserver` (`mkfifo`, open `O_RDWR`), writes N − 1 tokens (lforge's own is the implicit one) and exports `LFORGE_MAKEFLAGS=-j<N> --jobserver-auth=fifo:<abs path>` to its children;
  - the fifo is unlinked on exit. A fifo left by a killed lforge holds no tokens (a fifo's bytes die with its last open fd), and the next start replaces it.
- **The scheduler:**
  - a ready queue over the target DAG (topo.logos already gives the edges);
  - one job runs on lforge's implicit token, and each other job starts once a token is read;
  - the token goes back when that job's process is reaped;
  - **the wait is one `poll`** over the fifo (`O_NONBLOCK` read after `POLLIN`, since another client may take the byte first) and one pidfd per running child (`pidfd_open`, Linux ≥ 5.3; the machine runs 6.8). The scheduler never sits in a blocking `read`: a blocked read with all N tokens held by exited but unreaped children deadlocks, because their tokens return only at reap;
  - a readable pidfd is reaped with `waitid(P_PIDFD)` / `waitpid(pid)`, so lforge needs no `waitpid(-1)` and no SIGCHLD handler. Where `pidfd_open` fails (ENOSYS), the poll takes a 50 ms timeout and lforge `try_wait`s each child. That is simpler than a SIGCHLD self-pipe and needs no signal handler.
- **Per-file mode:** `build_lib`'s `--only-file` compiles become jobs in the same queue. That ends the unbounded fan-out.
- **On failure**, as cargo: no new job starts, running ones are reaped, and the build fails.
- **Token recovery:** a child killed while holding tokens loses them; the protocol has no owner per byte. lforge restores them where it can know the count, at quiescence: when no job is running, every token but lforge's own must be in the fifo, so lforge tops the fifo up to N − 1. Under an inherited jobserver lforge never refills: the server owns the count, as make does.

**D7. Groups (ADR 0050) are scheduled as cargo schedules crates.**
- A group member is a node of lforge's DAG.
- `depends <group>` is an edge to every member the group file lists.
- Members with no path between them (mem-bt ∥ mem-wql, lcm-rt ∥ mem-bt/mem-wql) run at once, each on its token, and their units and bodies draw from the same pool.
- With D5(a), a dependent member starts on its dependencies' metadata archives, as cargo starts a crate on `.rmeta`.
- **Deferred (G2, decided by the coordinator):** no lforge project has a group today; the only grouped build is the stdlib, and it stays on CMake (D8, R5). Groups enter lforge with the first grouped lforge project. R4 is pipelining only.

**D8. The stdlib build under CMake + ninja.** lforge cannot be its server, so the stdlib build gets its jobserver in one of these ways:
0. **logosc hosts the server:** `logosc --jobserver -j N -- <cmd>`.
   - It makes the fifo, writes N − 1 tokens, exports the auth (`LFORGE_MAKEFLAGS` and `MAKEFLAGS=--jobserver-auth=fifo:<path>`, the form ninja ≥ 1.13 reads), runs `<cmd>`, waits for it and unlinks the fifo.
   - It shares `jobserver.cpp` with the client (R2): a few dozen lines.
   - logosc is built before the stdlib, so this needs neither an installed lforge nor make ≥ 4.4.
   - With ninja ≥ 1.13, ninja's edges and logosc's threads share one pool: the full D1 bound. With ninja 1.11 the bound is the edges running plus N − 1, as in (2) but without make.
1. **An inherited fifo server and ninja ≥ 1.13.** The fifo server is make ≥ 4.4, or an installed lforge with `lforge jobserver -j N -- cmake --build build`. ninja's edges and logosc's threads then share one pool: the full D1 bound.
2. **System tools only.** make 4.3 serves the pipe style through `scripts/jobserver.mk`, a one-rule makefile whose `+` recipe runs `cmake --build`. The fds reach logosc through cmake and ninja 1.11, which inherit them (R5 checks this). logosc's threads are bounded by the pool, but ninja 1.11's edges are not. The bound is the edges running plus N − 1.
3. **Plain `cmake --build` (no jobserver), as rustc without cargo.** Each logosc has its private pool (D2), and CMake adds a static split, as LLVM's `LLVM_PARALLEL_COMPILE_JOBS`:
   - the stdlib compile and wait edges go in `JOB_POOL logos_stdlib` of depth D = the widest antichain of the member DAG (3 after ADR 0050);
   - the edges get `LOGOS_EMIT_WORKERS = max(1, hw / D)`;
   - the detached children still escape ninja, so this is a bound per edge, not a global one.

   **Decided** (User, «пойдет и FIFO. только имей в виду, что lforge когда-нибудь заработает и на винде»):
   - **(A), the default:** (0) with ninja ≥ 1.13 as the fifo client, which gives the full D1 bound.
   - **(B), the fallback:** when the configured ninja is older, (0) with that ninja, where only logosc's threads are bounded. CMake prints one status line saying so.
   - **Build dependency:** ninja ≥ 1.13 is detected, not required and not vendored.
   - (1)–(3) remain possible by hand.

**D9. Where rustc uses `mod`, we use our own mechanisms.**
- **Unit partition:** rustc partitions CGUs by source `mod`, then merges them down to the limit. Ours is the hash of the link name into a fixed N (ADR 0049 R1). Tokens never change N, so there is no merge step to make schedule-dependent.
- **Incremental reuse:** rustc reuses CGUs keyed by their module path. There is none in logosc. The reusable unit is the file (lforge `--only-file`, freshness by mtime) and the group member (its archive and its D4 digest). Unit-level reuse is not in scope.
- **Crates:** rustc's crates are our group members (ADR 0050) and lforge targets.
- **rmeta/rlib:** rustc's `.rmeta`/`.rlib` split is our ADR 0049 R3 metadata archive / final archive.

**D10. Windows is a design constraint; implementing it is not in scope.** lforge and logosc each talk to one small abstract jobserver:
- `create(N)` or from the environment;
- `try_acquire` → a token, plus a waitable handle that says when trying again may succeed;
- `release(token)`;
- the auth string for children.

**Decided** (User, «ладно, делаем как предлагаешь с fifo на posix и семафорами на винде»): the fifo on POSIX (Linux, macOS), and later a named semaphore on Windows, both behind this one interface.
- The fifo (and the inherited `R,W` pipe, D2) is the one implementation now.
- The Windows one is what make and the jobserver crate use: a named semaphore, `--jobserver-auth=<name>`. There is no Windows code.

**Considered: POSIX named or SysV semaphores on POSIX.** They exist on Linux and macOS, and SysV `SEM_UNDO` would even restore tokens a killed holder took. Not taken, for three reasons:
- they cannot be polled together with child exits, so they would need a helper thread;
- macOS has no `sem_timedwait`, and its unnamed `sem_init` returns ENOSYS;
- they break the GNU make / ninja 1.13 / jobserver-crate protocol, which on POSIX is a fifo or a pipe.

Where unix-only mechanisms reach the design, and what each becomes on Windows:

| place | unix | Windows |
|---|---|---|
| lforge's wait (D6) | `poll` over the fifo + one pidfd per child (timeout fallback) | `WaitForMultipleObjects` over the semaphore + process handles |
| logosc's acquirer (D3) | `poll` over the fifo + an eventfd | `WaitForMultipleObjects` over the semaphore + an event |
| R3's detach (D5 b) | `fork` | none: no fork, so the D5(a) notify form is the only pipeline |
| write-back on interrupt | SIGINT/SIGTERM/SIGHUP handlers | console ctrl handlers |

The scheduler and the pools see only the interface and a "wait for any of these handles" call, which is the platform part.

## Steps

Each step declares a diff budget before the code. Gates follow the commit/merge tiers. No step changes archive bytes.

- **R0.** This text.
- **R1. lforge as server** (D6), first (User). **Done .** Cargo's points were re-checked against its source first (see Facts). Before R2 a logosc ignores the pool (its private pool, as today), so R1 bounds processes, not threads.
  - **Build:** `std.process` gets `mkfifo`, `pidfd_open`, a `poll` over a fifo fd and a set of pidfds, and a non-blocking token read/write. That is a stdlib change, so `abi/logos.abi` is regenerated and the minor version bumped in the same commit. lforge gets:
    - `lforge.jobserver`: the D10 interface and its unix fifo implementation, with the wait-for-any as its platform function;
    - the ready-queue scheduler (one for `build`, `build_lib`'s files and `test`), which sees only the interface;
    - the export, the quiescent refill and `lforge jobserver -j N -- <cmd>` (D8.1).
  - **Gate `logos_09_lforge_jobserver`:** a fixture project of 6 libs with two independent chains and 20 files.
    - (i) running logosc/cc processes ≤ N at N ∈ {2, 8} (sampled), and the fifo count balances; after R2, the same gate checks working threads ≤ N from the trace;
    - (ii) the outputs are byte-identical to `-j1`;
    - (iii) a failing file stops new jobs, and the fifo is gone after exit;
    - (iv) a child killed with SIGKILL holding tokens is refilled at quiescence, and the build still fails;
    - (v) inherited mode: under a test-owned fifo, lforge makes no pool and never refills;
    - (vi) the reap deadlock: N = 2, 40 jobs whose children exit at once (`true` as the compiler), run 50 times under a 60 s timeout. There is no hang, and the fifo holds N − 1 bytes after each run. Control: with the wait made a blocking `read`, the run hangs.
  - **Control:** today's lforge, unbounded, exceeds N in (i).
  - **Budget:** lforge net +300, stdlib +70 (pidfd/poll/fifo surface); gate +180. The D10 interface costs no extra lines: it is how the code is cut, not a second implementation.
  - **What was built:**
    - `std.process`: `Child::pidfd`, `Child::try_wait`, `poll_readable`, `fifo_create`, `fifo_open` (`O_RDWR | O_NONBLOCK | O_CLOEXEC`) and the one-byte `fd_read_byte` / `fd_write_byte` / `fd_close`; `std.env::set_var`.
    - The ABI change is additive: +69 rows of `abi/logos.abi`, none removed, so no version bump.
    - `lforge.jobserver`: `Jobserver` (`try_acquire`, `release`, the waitable fd, the `LFORGE_MAKEFLAGS` export, the quiescent refill) and `Sched` (`submit`, `next_done`, `run_all`, `stop`, `finish`).
    - A pidfd per child wakes the poll, and every running child is then `try_wait`ed. Where there is no pidfd, the poll takes a 50 ms timeout.
    - `builder`: a target is phases of jobs (`target_jobs`): a lib is files, `ar`, `--seal-archive`; a bin is its compile and its link.
    - `cmd_build_selected` runs the targets as a DAG on one `Sched`. `cmd_test`'s compile, link and run rounds use it too, and `run_jobs`' waves are gone.
    - `build_lib` (externals, `doc`, `test`) builds one target on a pool of its own, which is the inherited one when the outer pool is exported.
    - `lforge jobserver -jN -- <cmd>` (D8.1) also exports `MAKEFLAGS`.
  - **CLI:** `-jN` / `--jobs=N` with the value attached, else `LFORGE_JOBS`, else the logical CPUs. A detached `-j N` would be taken for a positional target name.
  - **Inherited jobservers:** an inherited pipe-style (`R,W`) jobserver is refused with a warning and lforge uses its own pool, as ninja 1.13 does; its blocking read cannot be polled without stealing another client's byte.
  - **Gate `logos_16_lforge_jobserver`** (tier commit), all seven cases green:
    - (i) peak compiles 2 at N=2 and 8 at N=8, where the two chains overlap;
    - (ii) the `-j1` and `-j8` per-file objects are identical;
    - (iii) and (iv) green;
    - (v) the test-owned pool gets its 3 tokens back, with a peak ≤ 4 and no own fifo;
    - (vi) 50 runs, no hang;
    - (vii) `-j3 2`.
  - **Controls:**
    - main's lforge (no pool) peaks at 4 compiles in (i) at `-j2`;
    - an lforge whose token wait was a poll on the pool alone (a blocking read in effect) hung in 20 of 20 runs of (vi), and this lforge in 0 of 20.
  - **Diff:** lforge +503 / −220 (net +283, against +300); stdlib +92 (against +70, accepted). It went to: `poll_readable` and its section header 22, because the `pollfd` array is packed by hand into `i64`s; `fifo_create` / `fifo_open` 17; the three one-byte fd helpers 18; `pidfd` and `try_wait` 17; `set_var` 13; the externs 4; one `use` 1; gate +129, registry +4, census pins +3.
  - **Not done in R1:** `lforge build` still writes its jobs' output to the inherited stdio, so output from parallel targets interleaves line by line, as before.
- **R2. The logosc client and the token-gated `on_pool`** (D2, D3, D4). **Done **, on main with the race fix (3ce4b5b42) and rebased onto ADR 0050 R1–R3 and deem R7 (14a0f9573, the mem and lcm groups). It needs the `layout::end_gen_round()` race fix (ADR 0049 R4's finding) on main first; rebase before starting.
  - **Build:** `jobserver.{hpp,cpp}`: the parse, open, private pipe, acquire/release with poll + eventfd, a write-back-all at exit and on signal, and `logosc --jobserver -j N -- <cmd>` (D8.0). `on_pool` is reworked as D3 and sees only the D10 interface (the acquirer's poll + eventfd is the unix implementation). An optional `LOGOS_JOBSERVER_TRACE=<file>` appends `pid tid +|- monotonic_ns` per token.
  - **Gate `logos_09_jobserver`:** a test-owned fifo with K ∈ {1, 2, 4} tokens, then `--emit-module` of `shardgate_iso` and of the R4 240-function module:
    - (i) the archive and diagnostics are byte-identical to the no-jobserver W=1 build for every K;
    - (ii) the trace's peak held count is ≤ K − 1 extra, plus the implicit one;
    - (iii) the fifo holds K bytes again after exit, also after a SIGTERM mid-codegen;
    - (iv) a malformed `MAKEFLAGS` is a warning and the build succeeds.
  - **Control:** with the gating off, (ii) fails at K=1: 16 threads start.
  - **Budget:** src net +200 (D10 included); gate +150.
  - **What was built:**
    - `jobserver.{hpp,cpp}`: `inherited`, `try_acquire`, `release`, `wait(cancel_fd)`, `block_signals`, `serve`. The auth is the last `--jobserver-auth=` (else `--jobserver-fds=`) of the first non-empty LFORGE_MAKEFLAGS, MAKEFLAGS, MFLAGS. A fifo is opened `O_RDWR | O_NONBLOCK`. An `R,W` pair is checked (`fstat` is a fifo, W is open) and its read end reopened through `/proc/self/fd/R` with `O_NONBLOCK`, so the flag is not set on make's shared file description. Negative fds disable the pool silently, as make means them. Anything else is rustc's warning text and a private pool.
    - The private pool (no inherited one) is a `pipe2` of `knee_workers() − 1` bytes, as rustc's `Client::new(limit)`. With no pool given, threads and output are as before R2.
    - `on_pool`: the calling thread runs on the process's implicit token. An acquirer thread polls the pool and an eventfd, and starts one worker per token read, up to `min(workers, n) − 1`. A worker gives its token back when the index counter runs out. The calling thread signals the eventfd when it runs out, so the acquirer stops without a timeout.
    - `emit_workers()`: under an inherited pool, and with `LOGOS_EMIT_WORKERS` unset, the ceiling is the hardware threads and the pool is the bound (D3). Otherwise it is `knee_workers()`, the old value.
    - Signals: the bytes held are kept in 1024 atomic slots. Handlers for SIGINT, SIGTERM, SIGHUP and SIGABRT are installed only where the disposition is `SIG_DFL`; each writes every held byte back, then re-raises. Pool threads block INT, TERM and HUP, so the handler runs on the main thread. A spin lock taken around each pool read/write plus slot change makes the handler wait out a thread mid-change. Without it, the SIGTERM case lost 1 of 7 tokens.
    - `logosc --jobserver -jN -- <cmd>` (D8.0): the fifo is `$TMPDIR/logosc-jobserver.<pid>`, exported as both MAKEFLAGS and LFORGE_MAKEFLAGS. SIGINT is ignored while `<cmd>` runs, the fifo is unlinked after, and the exit status is `<cmd>`'s.
    - D10: `on_pool` sees only these calls. The eventfd is the unix side of `cancel_fd`; Windows would use an event handle.
  - **Gate `logos_09_jobserver`** (tier commit, 8 processors). It takes a generated 120-function module at -O2 (16 units, the BC on the pool) instead of `shardgate_iso`, because one module exercises both pools. Results:
    - K=1: extra 0, running 1. K=2: 1 and 2. K=4: 3 and 4, twice. "Extra" is the trace's peak of tokens held; "running" is the peak of threads in state R, sampled from `/proc`, which is the independent check.
    - The archive is identical to W=1 with no pool in every run.
    - The pool count is restored at each K, and to 7 of 7 after a SIGTERM taken while tokens are held.
    - A malformed auth warns, and the archive is still identical.
    - `--jobserver -j3` gives `-j3 2`.
  - **Control:** with `on_pool` not taking tokens, the gate fails: 16 threads ran at every K; "no token was ever taken"; and the SIGTERM case fails. The first version of the sampler (shell, before the rewrite below) saw 31 at K=1.
  - **One scheduler:** `logos_00_one_scheduler_lint` reddened the first version of the gate for its two `&` jobs: the pool holder and the sampled compile. Neither was a fan-out, since one logosc runs at a time and lt reserves 8 processors. They were removed rather than respelled: the gate now holds the pool on its own fd 3, and one python driver runs and samples each compile. The sampler gained a floor (≥ 2 running at K=4), so a sampler that sees nothing is red.
  - **TSan** (on R2 over 55dc1d07a, before the rebase onto ADR 0050): a `-fsanitize=thread` logosc (`target_clones` dropped from `chunk_sum`) emitted each stdlib layer (lang, mem, lcm, std) with its build command at -O2, under a test-owned fifo of K ∈ {1, 2, 4, 8} and with no pool (`LOGOS_EMIT_WORKERS=8`). Result: 20 of 20 runs had 0 reports, under the one standing suppression (`getAttrNameToKindMapping`, an uninstrumented LLVM static). Each pool count was restored (K − 1). Each layer's archive was byte-identical across all five settings.
    - After the rebase (02f2d4eb0), all four layers were rerun at K=8 and std at K=1: 0 reports in 5 of 5 runs, the pools were restored, and std was byte-identical at K=1 and K=8.
  - **Diff:** src +236 net (against +200): `jobserver.cpp` 177, `jobserver.hpp` 21, `compile_pipeline.{hpp,cpp}` +35, `main.cpp` +3, `CMakeLists` +1. The overrun is three things the budget did not price: `R,W` validation and the non-blocking reopen (13), the signal write-back with its lock and `block_signals` (~30), and the trace (9). Gate +122, registry +5, census pins +4.
- **R3. The token across the fork** (D5 b, c). **Done .**
  - **Build:** a non-blocking acquire before `pipeline_detach`; the child's write-back; the waiter's temporary release.
  - **Gate:** `logos_09_pipeline_signals` extended:
    - the fifo count is restored after a normal build, after Ctrl-C, and after an orphaned child finishes;
    - with 0 free tokens the compile finishes in-process and the archive is identical.
  - **Control:** without the waiter's release, the trace shows the waiter holding a slot for the whole child lifetime.
  - **Budget:** src net +60; gate +60.
  - **What was built:**
    - `pipeline_detach`: under an inherited pool, one `try_acquire` before the fork. The child keeps that byte as its base: it is in the held slots, which fork copies, so the inherited handlers write it back. `pipeline_finish` releases it at the end. With no pool, nothing changes. With no token free, the compile finishes in-process with a note on stderr, the same path as "threads alive".
    - `jobserver::lend_implicit` / `reclaim_implicit(polls)`: `wait_archive` writes one byte before it blocks on the flock and reads one back after it (blocking, `polls = -1`). Its signal handlers stay installed until the reclaim is done.
    - On an interrupt the waiter first SIGTERMs the child, then waits up to 2 s for a byte. The child may have taken the lent byte as an extra; it comes back only through the child's write-back. Reclaiming first, without blocking, left one surplus token after Ctrl-C, which the gate caught in the first run.
    - `Locked` now blocks INT, TERM and HUP while held. The child's and the waiter's main threads take the lock themselves, and a handler interrupting its own thread's holder would spin forever.
  - **Gate `logos_09_pipeline_signals`:** the existing cases run under a test-owned pool of 3 free tokens, held on the gate's fd 3:
    - the pool holds 3 after `-j1` and after Ctrl-C;
    - it holds 4 after the orphan, with the wait edge SIGKILLed after its lend (the gate waits for the trace's `l`). A lent token whose owner dies by SIGKILL is a surplus that no handler can take back. The protocol has no owner per byte; under lforge, the quiescent refill only tops up and never drains;
    - in `-j1` the child releases tokens between the waiter's `l` and `r`;
    - a new case 4: with 0 free tokens, ninja's log shows no detach, the archive is identical, and the pool is empty again.
  - **Controls:** with the lend and the pre-fork acquire both disabled, case 1 is red ("the wait edge held its slot") and case 4 is red ("detached with no token free"). The reclaim-before-kill order left 4 tokens after Ctrl-C.
  - **TSan:** `pipeline_signals_gate.sh` was run with a `-fsanitize=thread` logosc. Its LIBDIR held a reference `liblogos-std.a` built by that same binary (no pipeline, no pool), so every identity check is an exact `cmp` with no stamp normalisation.
    - The sanitizer runtime starts a background thread, so the "threads alive" guard kept the compile from forking. The TSan tree only (never main) lets that one thread pass, and TSan handles its own thread across `fork`.
    - Results: 0 reports from every process (the parent, the forked child, the waiters). All four identity checks are byte-exact. Case 1 (the lend window) and case 4 (no token) pass.
    - Cases 2 and 3 do not reach their signal paths under TSan, so the write-back from handlers is not covered there. In 2, the waiter's SIGINT handler ran only after `flock` returned: TSan delivers asynchronous signals at intercepted calls only, so the child was never SIGTERMed and ran to its end. In 3, the slow-starting TSan waiter was SIGKILLed before it lent anything, so there was no surplus.
    - The uninstrumented logosc passes both cases (the gate above).
  - **Under ninja 1.11,** which is not a jobserver client, the waiter's lent byte is a slot ninja never took: while it waits, logosc's threads may hold one token more than N − 1. This is the D8(2) bound (edges running plus N − 1), unchanged.
  - **Diff:** src +59 / −9 (net +50): `emit_module.cpp` +17, `jobserver.{hpp,cpp}` +33. Gate +43 / −4.
- **R4. Pipelining under lforge** (D5 a). Groups are out (D7, G2; the coordinator decided it). **Done .**
  - **Decision "B" (coordinator):** an lforge lib is one whole-module job, `--emit-module --pipeline <meta> --notify`, as cargo runs one rustc per crate. This is the default. Per-file mode (one `--only-file` job per stale file, the pre-R4 scheme) stays behind `lforge build --per-file` / `LFORGE_PER_FILE=1`.
  - **User,, on the measurement below:** «одним заданием» (as one job). Whole-module stays the default in release too; per-file stays behind `--per-file`.
  - **Build:**
    - logosc `--notify` (D5 a): no fork; after the metadata archive is written, logosc prints `logosc: artifact metadata <meta>` on stdout and finishes the archive in-process. No pipeline lock is taken: there is no child to wait for.
    - `std.process`: `Child::stdout_fd`, the read end of a piped stdout, for a poll (one `abi/logos.abi` row, additive).
    - lforge's scheduler: a notify job's stdout is piped; `wait` polls it with the pidfds; the notify line becomes an event, other lines pass through; at exit the pipe is drained to EOF before the reap.
    - lforge's DAG: a fourth state, metadata out. A lib starts when every lib of its dependency closure is done or has its metadata out; a bin needs its whole closure done (it links the archives).
    - Metadata archives live in `<out>/_meta/lib<name>.a`; `-L <out>/_meta` comes before `-L <out>`. A lib with C/asm sources adds its objects with `ar r` and re-seals. A per-file build unlinks the lib's metadata archive so it cannot shadow the archive.
  - **The closure (a pre-existing defect, fixed here):** with libs a ← b ← c, compiling c failed ("cannot find package 'a'"), and the bin on c aborted ("`c` refers to types of `b`, whose archive is not on the search path"). Reproduced with the pre-R4 arguments. lforge now writes the transitive sibling deps into the generated `depends`, the bin's `--extern` list and the readiness check.
    - **A divergence from cargo:** cargo gives rustc only the direct deps as `--extern`, and the transitive ones as `-L dependency=<dir>`: findable, not nameable. Putting the closure into `depends` makes it nameable, so c can `use a` without declaring it.
    - It follows from packages not being crate-scoped (ADR 0050 D3), not from R4. logosc has no path that makes an archive findable but not nameable: `module_archives` is filled only from `--extern` and `depends`, and `-L` is a search path only. The fix comes later, with crate-scoped visibility.
  - **Gate `logos_16_lforge_pipeline`** (`tests/lforge/pipeline.sh`): libs a (4 files, 160 functions) ← b ← c and a bin m on c returning 42; a wrapper logosc logs each compile's start and end.
    - (i) at -j8, b starts before a's logosc exits, and c before b's;
    - (ii) at -j1 no compile overlaps another, and every archive is byte-identical to -j8's;
    - (iii) m's compile starts after c's logosc exits, and m returns 42;
    - (iv) `--per-file` over the same tree rebuilds, m returns 42, and no metadata archive is left.
    - **Control:** with lforge not reading the notify line, (i) is red.
    - The R1 gate (`tests/lforge/jobserver.sh`) pins `LFORGE_PER_FILE=1`: its counts are per-file.
  - **The fork bomb:** the first gate set `LOGOSC=<wrap> REAL="$LOGOSC"` on one line. Bash applies prefix assignments left to right, so the wrap ran itself without end (~87k processes; the machine froze twice). Now the real compiler is exported before any prefix, and the wrap exits 97 when its target is empty or is the wrap itself (checked under `TasksMax=64`). Every gate and measurement of this step runs under `systemd-run --user --scope -p MemoryMax=40G -p TasksMax=4096`.
  - **Measurement** (coordinator-authorised; the machine was shared with deem, load 25–28): `conuco/memoria`, 3 libs (ctr: 4 files, 226 lines; store: 2 files, 168 lines, on ctr; testkit: 1 file, 6641 lines). W = whole-module, P = per-file. c8 / c32 = clean at -j8 / -j32; e8 = one file of ctr touched after a clean build, rebuilt at -j8. 3 interleaved pairs, alternating order; `logosc 0.124.0-preview+jobserver-gaee55cc2`. Medians (min–max); user is user CPU in s; RSS is the largest single process.

    | profile | case | W wall | P wall | W user | P user | W RSS | P RSS |
    |---|---|---|---|---|---|---|---|
    | debug | c8 | 10.7 (6.2–11.6) | 11.1 (7.9–11.8) | 14.4 (8.3–15.7) | 40.2 (30.7–42.7) | 456 MB | 451 MB |
    | debug | c32 | 9.6 (6.0–10.0) | 5.6 (5.6–10.0) | 13.4 (9.4–14.1) | 23.8 (23.5–38.1) | 469 MB | 468 MB |
    | debug | e8 | 5.7 (4.9–9.0) | 8.1 (7.5–9.2) | 5.6 (4.6–8.8) | 8.1 (7.5–9.2) | 455 MB | 457 MB |
    | release | c8 | 12.8 (11.9–16.1) | 12.1 (7.3–12.1) | 44.6 (36.7–53.3) | 43.7 (26.6–44.1) | 990 MB | 458 MB |
    | release | c32 | 14.5 (8.8–14.9) | 11.6 (9.7–12.3) | 58.6 (38.5–60.2) | 45.4 (37.0–45.7) | 1.8 GB | 473 MB |
    | release | e8 | 10.9 (6.5–14.8) | 7.9 (6.8–8.8) | 25.8 (14.5–28.9) | 8.0 (6.9–8.9) | 1.08 GB | 460 MB |

    - The spread within a cell reaches 2× (shared machine), so the walls do not separate except release e8. User CPU and RSS do.
    - **Debug:** W spends 36–56 % of P's user CPU on a clean build (one front end per lib instead of one per file; not profiled) and less on the edit.
    - **Release:** W saves no CPU on a clean build and costs more at -j32 (58.6 vs 45.4 s user, sys 10 vs 2.5 s). W's largest process is 2–4× P's (one logosc compiles a whole lib on many workers). The edit rebuilds all of ctr: re-run by hand, 13–15 s wall and 29–31 s user against P's 8 s for one file; store and testkit stay up to date in both modes.
    - **The release cost is the reason for the next step** (Rn+1 below): on memoria, W's peak RSS is 2–4× P's and a one-file edit costs ~3× P's CPU. The cause was a hypothesis: a small lib still gets the fixed 16 codegen units. Rn+1 priced it (the cost follows the unit count) and set the default to the physical core count.
  - **Diff:** lforge +277 / −115 (net +162, the closure included; budget +200). logosc +16 / −2. std +3, ABI +1. Gate +96, registry +4, census pins +4 / −3.
- **R5. The stdlib under CMake** (D8). **Done .** User picked the default (D8, "Decided": (A) and (B)), so that precondition was met before R5 started.
  - **What was built, as the coordinator chose:** D8.0 with (A)/(B), as decided. (1)–(3) stay hand use, with no code: no `scripts/jobserver.mk` and no `logos_stdlib` `JOB_POOL`. The Build line written before the decision (D8.3 pool, D8.2 makefile, D8.1 detection) is superseded.
    - CMake reads the configured ninja's version and prints one status line: `logos: jobserver (A)` for ninja ≥ 1.13 (one pool bounds ninja's edges and logosc's threads), else `(B)` (the pool bounds logosc's threads, not ninja's edges).
    - `scripts/build-jobserver.sh [-jN] [-B dir] [args]` builds `logosc`, then runs `logosc --jobserver -jN -- cmake --build <dir> [args]`. No `-j` reaches ninja: a ninja ≥ 1.13 takes its width from the pool. Plain `cmake --build` is unchanged: each logosc on its private pool (D2).
  - **Gate `logos_09_jobserver_stdlib`** (tier_full, ~30 s): `logosc --jobserver -j4` serves ninja over a generated `build.ninja` of three members with no path between them (mem-bt, mem-wql, lcm-rt), each rebuilt at -O2 against the final archives:
    - (i) every archive is byte-identical to the build's;
    - (ii) the compiles took tokens, so (iii) is not vacuous;
    - (iii) the tokens held at once, merged across the processes' traces, never exceed 3;
    - (iv) after ninja exits the pool holds 3.
    - **Control:** ninja without `logosc --jobserver`: (iii) is red (15 held at once, each logosc on its private pool), and (iv) has no pool. On this machine: 3 processes took tokens, peak 3 of 3.
  - **(A) not exercised: no ninja ≥ 1.13 on this machine** (ninja 1.11.1, make 4.3). Per D8, ninja is detected, not vendored or downloaded. The gate prints whether (A) or (B) was the one run.
  - **Diff:** CMake +14, script +12, `NOT_GATES` ground +4 (budget +60). Gate +66, registry +4, census pins +4 / −3.
- **R6. lt as server.** **Done .**
  - **Build:** `scripts/lt` makes the fifo, sized `-j`, and sets `LFORGE_MAKEFLAGS` for tests, so module-compiling gates draw from the corpus' pool instead of each starting 16 threads. Program compiles are `-O0`, one unit, borrow check on one worker, so they change nothing.
  - **What was built:**
    - Each `lt run` makes `<build>/lt-pool.<pid>.<run>` (unique per tree, process and run; deem runs lt in another tree at the same time) with N − 1 tokens (N = `-j`), and gives every test `LFORGE_MAKEFLAGS=-jN --jobserver-auth=fifo:<path>`.
    - The fifo is removed at the end of the run, on any exit (atexit), and on Ctrl-C/SIGTERM. The signal handler ends in `os._exit`, which skips atexit, so it unlinks the fifo itself (checked: SIGINT during a run, rc 130, no fifo left).
    - lt's own scheduling (its slots, `processors` per test) is unchanged. So the bound is the tests running plus N − 1 extra threads, the D8(B) kind of bound. A token lost to a killed test only shrinks the extras and can never block lt's scheduling. At the end, lt counts the fifo: `lt: pool 31 of 31 tokens back`, or how many were lost.
    - logosc's trace gains an `i` line when it connects to an inherited pool, before any token, so a client that got no token is still visible as a client.
  - **The gates whose subject is a thread count or a pool of their own** unset the inherited pool: `bc_pool_gate` and `emit_shards_gate` (W threads), `tests/lforge/jobserver.sh` and `pipeline.sh` (lforge's own pool and `-j`; under an inherited pool lforge becomes its client). `jobserver_gate` and `jobserver_stdlib_gate` already did, and `pipeline_signals_gate` exports its own.
    - **Census by property:** the gates that set `LOGOS_EMIT_WORKERS`, plus the ones that measure scaling or time.
    - `dep_scaling` (callgrind Ir of `-O2 -c`), `bc_liveness_scaling` (fact counts), `parse_once` (`--stats` parse counts) and `deem_circuit_tick_scale` (callgrind of the produced program) do not depend on the pool. A program compile (`-c`) never reaches `on_pool`: `g_bc_workers` stays 1 unless `--emit-module` sets it.
    - The only gates with wall-clock timestamps are lforge's `jobserver.sh` and `pipeline.sh`, unset above.
  - **Gate `logos_09_lt_pool`** (tier_commit), run by lt:
    - (i) `LFORGE_MAKEFLAGS` names an existing fifo;
    - (ii) an -O2 `--emit-module` of a 120-function module joins that pool (the `i` line), and its archive is byte-identical to a W=1 build with no pool;
    - (iii) it gives back every token it took.
    - How many tokens it got depends on the rest of the run, so that is printed, not asserted (first run: 76 taken, all given back).
    - **Control:** run outside lt, (i) is red.
    - Every byte-comparing gate of the corpus now runs under the shared pool, among them `logos_09_pipeline`, the 23 lforge tests and logos_26. That is the evidence that the pool moves no byte.
  - **Diff:** lt +22 / −1 (budget +50), logosc +1, unsets +4, gate +52, registry +4, census pins +4 / −3.
- **R7. Acceptance measurement.** This is run when the machine is not shared with other timing work. Each configuration is 5 interleaved clean runs, with the detached children reaped for CPU:
  - **Today's default:** `cmake --build` (ninja -j34, `emit_workers()` = 16), and lforge's current scheduler on the R1 fixture and on a lib with ≥ 40 files.
  - **Against it:** D8.0 (with ninja ≥ 1.13 if available), D8.1 and D8.3 at N = 32 for the stdlib; lforge with the pool at N = 32.
  - **Measured:**
    - clean wall, user, sys;
    - the time until `liblogos-std.a` is ready;
    - peak RSS;
    - the peak of working threads over time, from the trace merged across processes, and runnable logosc threads sampled from `/proc/*/task/*/stat` every 10 ms;
    - the idle tail in core-seconds (the ADR 0050 R4 profile).
  - **Acceptance:**
    - (i) working threads ≤ N at every sample under D8.1 and lforge (D8.2: ≤ edges + N − 1; D8.3: ≤ D × hw/D per edge set, stated not gated);
    - (ii) wall within noise of today's default or better (state the noise), with a lower user time expected;
    - (iii) every archive byte-identical to today's (W=1 ≡ W=N ≡ any K).
  - A loss in (ii) is named (lost pipelining overlap, the knee, poll latency) before any fix.
  - **Done .** The series ran 13:20:50–13:36:57 in a quiet window on a machine with no outside work (deem and the other agents ran nothing; no logosc, ninja or lt processes). Setup:
    - new: logosc and lforge 0.126.0-preview+jobserver-gd40f0ac7;
    - old: a build of 831df1c98, logosc 0.123.0-preview+detached-g28cd33c9 (the last code commit before R1);
    - ninja 1.11.1, governor schedutil, 16 cores / 32 threads.
  - **Method:**
    - Each rep ran in its own systemd scope. CPU and memory come from the scope's cgroup (`cpu.stat`, `memory.peak`, page cache included), so detached processes are counted.
    - Running logosc threads (state R, less the acquirer `logosc-jsacq`) were sampled from `cgroup.threads` about every 10 ms. Busy cores came from `usage_usec` every 0.25 s.
    - The idle tail is taken after the last sample with ≥ 3 logosc compiles running. The `logosc --jobserver` server process is not counted as a compile.
    - S = the 7 layer archives (and their metadata twins) deleted and rebuilt, with the compiler not rebuilt.
    - lforge: `build -j32 --release`, clean, on two fixtures:
      - "r1": the R1 gate's shape, 6 libs in two chains of 3, 4 files each, real code;
      - "wide": one lib of 48 files, a lib on it, and a bin.
    - Each fixture file holds 40 functions with loops, `Vec<String>` and a struct by `&mut`.
  - **Noise:**
    - The plan's load rule (redo a rep that starts at load1 > 2.0) was flawed: load1 is a 1-minute average and picks up the series' own previous rep (load0 3–22 after the first rep). The redo phase was cut, and the noise is stated as the spread of the 5 reps.
    - The pilot (S0, 68.2 s), the driver's dry runs and a later probe ran outside the window and are not in the table.
  - **Results:** medians of 5 interleaved reps, with [min–max]:

    | | wall s | user s | sys s | mem GB | std ready s | peak running threads | mean running | idle tail core-s / s |
    |---|---|---|---|---|---|---|---|---|
    | S0 `cmake --build` | 48.6 [48.3–49.4] | 237.4 [236.0–238.3] | 30.9 | 3.54 | 19.7 | 33 [33–34] | 5.2 | 261 / 9.7 |
    | S1 D8.0(B) `logosc --jobserver -j32` | 48.8 [48.3–49.3] | 254.4 [253.6–256.8] | 31.4 | 3.59 | 19.8 | 34 | 5.6 | 258 / 9.6 |
    | S2 D8.1 `lforge jobserver -j32` | 48.1 [48.0–49.0] | 253.1 [251.4–254.0] | 31.4 | 3.59 | 19.6 | 34 | 5.6 | 257 / 9.6 |
    | L0 r1 (old lforge) | 10.2 [10.2–10.3] | 33.9 [33.8–34.0] | 3.6 | 0.57 | | 55 [49–62] | 3.6 | 32 / 1.1 |
    | L1 r1 (lforge, pool) | 7.0 [6.9–7.1] | 49.2 [49.0–50.5] | 17.7 | 1.78 | | 32 | 8.3 | 57 / 1.9 |
    | L0 wide (old lforge) | 23.7 [23.6–24.0] | 582.9 [579.3–586.1] | 18.3 | 12.0 | | 123 [108–138] | 40.3 | 126 / 4.1 |
    | L1 wide (lforge, pool) | 6.1 [6.1–6.2] | 21.6 [21.5–21.7] | 5.9 | 1.13 | | 32 | 4.0 | 160 / 6.1 |

  - **(i) Thread bound:**
    - lforge with the pool never ran more than 32 threads: no sample above N in 10 reps.
    - Under S1/S2, ninja 1.11 is not a client, so each of its edges holds an implicit token and the bound is edges + N − 1 (the D8.2 form), not N. The peak was 34 with 7–8 compiles running; 10–29 samples of about 4,500 were above 32. S0, on private pools, also shows 33–34.
    - Token accounting: extra tokens held minus implicit tokens lent by waiters (D5 c, the trace's `l`/`r`) peaked at exactly N − 1 = 31 in every pool rep. The raw extra count reaches 33 because two waiters had lent theirs.
    - The old lforge ran 49–62 (r1) and 108–138 (wide) threads; on wide, 1,198 of 1,802 samples were above 32.
  - **(ii) Wall met; user time NOT met on the stdlib (+7%); cause open, hypothesis: the D3 ceiling under SMT.** Next step: a short probe at low load, user CPU only, outside a full quiet window, pinned `LOGOS_EMIT_WORKERS=16` against the default under the pool.
    - **Stdlib:**
      - Wall is within noise (spread ≈ 1%); the pool gains nothing here. The stdlib is 7 module edges, ninja 1.11 cannot widen them, and 5.2–5.6 of 32 threads run on average. The idle tail is unchanged (257–258 vs 261 core-s). D8.0(A) (ninja ≥ 1.13) was not exercised.
      - **The expected lower user time is not met:** user is +7% (237 → 253–254 s).
      - Named candidate, unproven: under an inherited pool the per-process ceiling is the unit or body count, not `emit_workers()` = 16 (D3). One process can then run more threads at once on 16 physical cores, and SMT inflates user time.
      - A probe with `LOGOS_EMIT_WORKERS=16` under the pool ran after the window at load 10–63, did not separate the cases, and is discarded. Open.
    - **lforge:**
      - wide: wall −74% (23.7 → 6.1 s), user −96% (583 → 21.6 s), memory 12 → 1.13 GB. The old per-file mode ran 48 compiles, each with a private pool of 16 threads.
      - r1: wall −31% (10.2 → 7.0 s), but user +45% (33.9 → 49.2 s) and memory 0.57 → 1.78 GB. This is the whole-module mode (R4) with N units per lib against one object per file, the price Rn+1 measured. It is not the pool.
      - L0 and L1 differ in compiler, lforge mode and scheduler. The rows compare the build before ADR 0051 with today's, not the pool alone.
  - **(iii) Byte identity:**
    - Stdlib: the 7 layer archives were byte-identical across all 15 S reps (S0, S1, S2) and at W=1 (one untimed rep with `LOGOS_EMIT_WORKERS=1`).
    - lforge: the archives differ between reps because each rep built in its own directory, and the fixtures carry no `id`, so the module tag is a hash of the output path. At one path:
      - new tree: -j32 ≡ -j32 ≡ -j1 on both fixtures (8 archives);
      - old tree: -j32 ≡ -j32.
- **Rn. A structural gate.** Wall time is not deterministic, so the gate checks token accounting instead:
  - the fifo count balances after every gate build;
  - the peak in the trace is ≤ K;
  - the K-independence of the bytes holds.
  - **Closed with no new gate: the gates of R1–R4 already check all three.**
    - Balance: `logos_09_jobserver` (iii), after the compile and after a SIGTERM; `logos_16_lforge_jobserver` (iv) and (v), a token restored after a SIGKILL and every token given back under an inherited pool; `logos_09_pipeline_signals`, exact counts 3 / 3 / 4 / 0.
    - Peak ≤ K: `logos_09_jobserver` (ii), the trace and the `/proc` sampler; `logos_16_lforge_jobserver` (i), overlap ≤ N.
    - K-independence: `logos_09_jobserver` (i), K = 1, 2, 4, 4; `logos_16_lforge_jobserver` (ii), -j1 ≡ -j8; `logos_16_lforge_pipeline` (ii).
- **Rn+1. The default unit count is the number of physical cores.** DONE.
  - **Priced first** (logosc 0.126.0-preview+jobserver-ga97d8a6c; release whole-module lforge builds of conuco/memoria; `LOGOS_EMIT_SHARDS` = 1 / 4 / 16 and per-file P; 3 interleaved reps; medians; load rose 7 → 36 during the run, so walls are noisy):

    | | clean -j8 wall / user / peak RSS | one ctr file touched, -j8: wall / user |
    |---|---|---|
    | N = 1 | 15.3 s / 24.2 s / 0.63 GB | 9.4 s / 9.2 s |
    | N = 4 | 6.3 s / 14.2 s / 0.73 GB | 4.9 s / 6.3 s |
    | N = 16 | 8.8 s / 29.1 s / 1.02 GB | 8.2 s / 20.3 s |
    | P | 14.3 s / 52.9 s / 0.63 GB | 9.1 s / 9.0 s |

    The cost follows the unit count (16 → 4 halves user time and cuts RSS by 0.3 GB), so the hypothesis holds for user time and RSS. N = 1 loses on wall time.
  - **Decision (User):** «число физических ядер на архитектуре. делаем и переменную окружения, и ключ командной строки, который имеет приоритет».
    - At -O1+, the default N is the number of physical cores (`physical_cores()`, compile_pipeline.cpp). On Linux this is the unique (physical_package_id, core_id) pairs in sysfs; elsewhere, or if sysfs gives nothing, it is `hardware_concurrency()`. macOS and Windows have a hook only.
    - `-C codegen-units=N` (or `--codegen-units=N`) beats `LOGOS_EMIT_SHARDS`, which beats the default. N < 1 is an error. -O0 stays at one unit unless N is given. `--only-file` stays at one unit.
    - N depends on the machine and the options, never on the token count (D4). lforge and CMake pass nothing new.
  - **The archive depends on the machine; its metadata does not.** Measured: std and mem-bt were rebuilt by one logosc with the same `--extern`s at 4 and 16 units. `.pkgi`, `.imp`, `.symx` and `.abi-layout/-closure/-pub` are byte-identical, and the D4 digest in `.dig` is equal. The `.o` members and the `.wr0` bytes differ. So a dependent does not rebuild when only N moves: `logos_09_metadata_digest` asserts this, with a dependent byte-identical across a 16- vs 4-unit dependency.
  - **Gates:**
    - `logos_09_codegen_units` checks: flag F + env E → F objects; env E → E; the -O2 default → P, where P is counted in the gate by `lscpu -p=CORE,SOCKET` (else sysfs); -O0 → 1; -O0 with the flag → F; N = 0 is refused. F, E and P are distinct.
      - Control: with the default set to `hardware_concurrency()`, (c) gave 32 objects against P = 16.
      - On this machine P = 16 equals the old constant, so (c) is the only case that tells the rule from the old constant, and only on a machine with a different core count.
    - Gates whose subject needs many units now pin 16, so they are not vacuous on a small machine:
      - `logos_09_emit_shards` (its module part; its stdlib part G checks P units);
      - `logos_09_jobserver` (the flag);
      - `logos_09_lt_pool`.
    - Gates that compare a build against the CMake-built stdlib keep the default, so both sides use the same machine's N: `logos_09_jobserver_stdlib`, `logos_09_pipeline` and `logos_09_pipeline_signals`. `logos_09_metadata_digest` already pins 16 and 4.

## Not in scope

- A jobserver *server* inside ninja or CMake. ninja 1.13 documents client mode only, and CMake's `JOB_SERVER_AWARE` is Makefile-only.
- A Windows implementation (D10 keeps the design open for it).
- Unit-level incremental reuse (rustc's CGU reuse by module path): there is no `mod`, and the file and the member are our reusable units (D9).
- Partitioning units by token count. N stays a function of the options and the machine, never of the tokens (ADR 0049 D2, Rn+1). Scaling N to the module's size (rustc) was priced in Rn+1 and not chosen.
- Parallel mono, sema or parse (ADR 0049 D4).
- Program compiles' borrow-check workers (they stay at 1).
- Distributed or cached builds.
