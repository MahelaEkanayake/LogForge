# ADR-005: POSIX worker pool built on the bounded task queue

- **Status:** Accepted
- **Date:** 2026-12-20

## Context

LogForge needs a reusable execution layer that can process independent log tasks concurrently. M3 already provides a bounded, thread-safe FIFO queue with blocking producer/consumer operations and permanent close/drain semantics. Implementing a second queue inside the worker pool would duplicate synchronization and ownership logic.

## Decision

Implement M4 as a fixed-size POSIX worker pool that owns and reuses the M3 task queue. The pool creates a configured number of `pthread` workers when `worker_pool_start()` is called. Each worker repeatedly pops a task, invokes a caller-provided callback, and destroys the task after the callback returns.

The public API uses an opaque `worker_pool_t` and separates creation, startup, submission, shutdown, and destruction. A successful submission transfers task ownership to the pool; a failed submission leaves ownership with the caller. The callback borrows the task for the duration of the call.

Shutdown closes the queue, wakes blocked producers, permits already accepted tasks to drain, and joins every successfully created worker. If `pthread_create()` fails partway through startup, the pool closes the queue and joins the workers that were created before returning an error. Stable per-worker argument records carry the pool pointer and worker ID.

## Rationale

- Reuses the tested M3 queue instead of duplicating FIFO, mutex, and condition-variable logic.
- Provides bounded backpressure when producers submit faster than workers consume.
- Gives each worker a stable identifier for later per-worker statistics.
- Makes task ownership explicit at every queue and callback boundary.
- Separates resource allocation from thread creation so startup and cleanup behavior can be tested independently.

## Consequences and constraints

- The pool is a reusable component; application integration remains a later milestone.
- The callback context is shared by all workers. The caller owns its lifetime and must synchronize concurrent access to mutable data.
- A callback must not free or retain the task pointer after returning.
- Callbacks must not shut down their own pool or recursively submit to the same bounded pool, which can deadlock if all workers block on a full queue.
- `worker_pool_start()`, `worker_pool_shutdown()`, and `worker_pool_destroy()` must be externally serialized. Before destruction, the caller must prevent new pool API calls and wait for all outstanding submissions to return.
- The advanced failure-injection tests use GNU linker wrapping and are specific to the GCC/GNU ld toolchain used by this project.
