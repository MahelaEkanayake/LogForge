# Task Queue Design — M3.2

## Scope

This document describes the first, sequential implementation of the bounded FIFO task queue. It uses a circular buffer of `log_task_t *` entries. **This M3.2 implementation is not thread-safe.** A mutex and condition variables will be introduced in a later stage before the queue is shared between producer and consumer threads.

## Public interface

The public interface is declared in `include/task_queue.h`. The implementation structure is opaque to callers.

- `task_queue_create()` allocates a queue with a fixed, non-zero capacity.
- `task_queue_try_push()` inserts a non-NULL task immediately, or returns `TASK_QUEUE_FULL`.
- `task_queue_try_pop()` removes the oldest task immediately, or returns `TASK_QUEUE_EMPTY`.
- `task_queue_size()` and `task_queue_capacity()` report queue state.
- `task_queue_destroy()` destroys tasks still owned by the queue and releases its storage.

## Circular-buffer state

The private queue structure stores:

- `buffer`: dynamically allocated array of `log_task_t *` slots;
- `capacity`: maximum number of queued tasks;
- `head`: slot of the next task to remove;
- `tail`: slot where the next task is inserted;
- `count`: number of tasks currently stored.

The principal invariants are:

1. `capacity > 0` after successful creation.
2. `0 <= head < capacity` and `0 <= tail < capacity`.
3. `0 <= count <= capacity`.
4. The logical FIFO sequence occupies `count` slots starting at `head`, wrapping modulo `capacity`.
5. Every occupied slot contains one non-NULL task pointer, and the queue owns each task in those slots.

Insertion and removal update their index using `(index + 1) % capacity`; neither operation shifts the remaining entries. Both operations are O(1).

## Ownership contract

A newly created `log_task_t` is initially owned by its producer/caller.

- Successful `task_queue_try_push()` transfers ownership to the queue.
- Failed push leaves ownership with the caller, which must decide whether to retry or destroy the task.
- Successful `task_queue_try_pop()` transfers ownership to the caller/consumer. That caller must eventually call `destroy_log_task()`.
- Failed pop transfers no ownership.
- `task_queue_destroy()` destroys every task still held by the queue. It does not affect tasks already popped.

A task pointer must not be inserted into the same queue more than once. Doing so would create multiple queue entries that refer to the same allocation and could cause double destruction.

Output pointer arguments have an explicit contract: `queue_out` must initially point to NULL, and `task_out` must initially point to NULL. The functions return `TASK_QUEUE_OUTPUT_NOT_EMPTY` rather than overwrite a pointer that may still represent an object owned by the caller.

## Full and empty behaviour

The queue is empty when `count == 0` and full when `count == capacity`. This explicit count distinguishes full from empty even when `head == tail`.

The `try_` operations are non-blocking. A full push and empty pop return status values immediately. Later M3 work will add blocking producer/consumer operations using a mutex and condition variables.

## Thread-safety

This implementation is sequential and must not be accessed concurrently. `task_queue_size()`, `task_queue_capacity()`, push, pop and destroy are not synchronized. Do not share a queue between threads until the synchronized implementation is completed and tested.
