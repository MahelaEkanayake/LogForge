# ADR-002: Each log task owns an independent input buffer

- **Status:** Accepted for M1
- **Date:** 2026-12-18
- **Decision owners:** LogForge project

## Context

The parsed record stores pointers into the source line. A file-reader or producer will reuse its input buffer for subsequent records. If a task only points into that reusable buffer, later reads could overwrite data that a queued task or worker still needs. If the producer frees the buffer too early, workers could dereference invalid memory.

## Decision

`create_log_task()` allocates one contiguous block containing the task structure
followed by its copied, null-terminated input buffer. The task owns the trailing
buffer region; the parsed record borrows pointers into it. `destroy_log_task()`
releases the combined allocation with one `free()` call.

The original ownership decision remains unchanged: a task must have an input
copy whose lifetime is independent of the reader's reusable buffer. The storage
layout was optimized in M8.5.8.2 to reduce each task from two allocator calls to
one without changing the queue/worker ownership contract.

## Ownership contract

- On successful creation, the caller owns the returned task.
- If creation fails, the function cleans up allocations it made and returns `NULL`.
- A successful queue insertion transfers ownership to the queue; a failed insertion leaves ownership with the producer.
- After a worker successfully dequeues a task, that worker is responsible for destroying it after processing.

## Consequences

### Benefits

- A producer can reuse its own input buffer without overwriting existing task data.
- Each task has a clear lifetime and cleanup function.
- The record fields remain valid while the task's owned buffer remains alive.

### Costs and constraints

- Each task requires one allocation sized for both task metadata and the input copy.
- Every successful task must eventually be destroyed.
- The queue and worker APIs must preserve the ownership contract.
- Record field pointers become invalid when the task is destroyed.

## Revisit when

Revisit this decision if allocation overhead remains a measured bottleneck or if a reusable task/buffer pool is introduced. Any alternative must preserve an explicit lifetime and ownership contract.
