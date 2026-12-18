# ADR-002: Each log task owns an independent input buffer

- **Status:** Accepted for M1
- **Date:** 2026-12-18
- **Decision owners:** LogForge project

## Context

The parsed record stores pointers into the source line. A file-reader or producer will reuse its input buffer for subsequent records. If a task only points into that reusable buffer, later reads could overwrite data that a queued task or worker still needs. If the producer frees the buffer too early, workers could dereference invalid memory.

## Decision

`create_log_task()` allocates a task structure and a separate buffer, copies the full null-terminated input line into the buffer, and parses that owned copy. The task owns the buffer; the parsed record borrows pointers into it. `destroy_log_task()` frees the buffer and then the task structure.

## Ownership contract

- On successful creation, the caller owns the returned task.
- If creation fails, the function cleans up allocations it made and returns `NULL`.
- A future successful queue insertion will transfer ownership only if the queue API explicitly documents that contract.
- If queue insertion fails, the producer retains ownership.
- After a worker successfully dequeues a task under the future ownership contract, that worker is responsible for destroying it after processing.

## Consequences

### Benefits

- A producer can reuse its own input buffer without overwriting existing task data.
- Each task has a clear lifetime and cleanup function.
- The record fields remain valid while the task's owned buffer remains alive.

### Costs and constraints

- Each task requires a task allocation and a buffer allocation in the current design.
- Every successful task must eventually be destroyed.
- The queue and worker APIs must preserve the ownership contract.
- Record field pointers become invalid when the task is destroyed.

## Revisit when

Revisit this decision if allocation overhead becomes a measured bottleneck or if a buffer-pool design is introduced. Any alternative must preserve an explicit lifetime and ownership contract.
