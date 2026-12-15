#pragma once
// The build's token pool, as a GNU make jobserver client (ADR 0051 D2, D10). The process
// holds one implicit token; every extra working thread holds one more, acquired here and
// released when it stops. The pool is inherited (LFORGE_MAKEFLAGS, MAKEFLAGS, MFLAGS:
// `--jobserver-auth=fifo:PATH` or `R,W`), else private with knee_workers() tokens.
// The unix implementation is a fifo/pipe fd and poll; Windows would be a named semaphore
// and WaitForMultipleObjects behind the same calls; `cancel_fd` would be an event handle.

namespace logos::compiler::jobserver {

bool inherited();              // a pool came from the environment
int  try_acquire();            // a token (its byte), or -1 when none is free now
void release(int token);
void block_signals();          // a pool thread's first call: signals go to the main thread
// The `--wait-archive` edge's implicit token, given to the pool while it blocks and taken
// back before it exits (the crate's release_raw / acquire_raw; ADR 0051 D5 c).
void lend_implicit();
void reclaim_implicit(int polls);   // up to `polls` 50 ms waits for a byte; -1: until one is free
// Blocks until a token may be free or `cancel_fd` is readable; true if cancelled.
bool wait(int cancel_fd);

// `logosc --jobserver -jN -- <cmd>`: serve a fifo pool of N tokens to <cmd> (ADR 0051 D8.0).
int serve(int argc, char** argv, int first);

}  // namespace logos::compiler::jobserver
