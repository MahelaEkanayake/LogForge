# Bounded Task Queue Design — M3

## Scope and status

The M3 task queue is a bounded FIFO queue of `log_task_t *` pointers. It uses a circular buffer protected by a POSIX mutex and two condition variables. It supports both nonblocking (`try_`) and blocking operations, as well as permanent closure and graceful draining.

The queue is implemented and tested as a reusable component. It is not yet wired into `src/main.c` as an end-to-end log-processing pipeline; producer/worker application integration belongs to subsequent work.

## Public interface

The opaque public type and API are declared in `include/task_queue.h`.

- `task_queue_create(capacity, &queue)` creates a queue with a fixed, non-zero capacity.
- `task_queue_try_push(queue, task)` attempts an immediate insertion.
- `task_queue_push(queue, task)` blocks while the queue is full and open.
- `task_queue_push_batch(queue, tasks, count, &submitted)` inserts as many leading tasks as fit after at least one slot becomes available.
- `task_queue_try_pop(queue, &task)` attempts an immediate removal.
- `task_queue_pop(queue, &task)` blocks while the queue is empty and open.
- `task_queue_pop_batch(queue, tasks, max_count, &popped)` removes up to the currently available number of tasks after at least one task arrives.
- `task_queue_close(queue)` permanently closes the queue and wakes all waiters.
- `task_queue_size(queue, &size)` reads the current size under the mutex.
- `task_queue_capacity(queue)` returns the immutable capacity.
- `task_queue_destroy(queue)` destroys remaining queued tasks and synchronization resources.

`task_queue_status_t` distinguishes success, full/empty results for nonblocking operations, invalid arguments, allocation failures, occupied output pointers, synchronization errors, and closure.

## Circular-buffer state and invariants

The private structure contains:

- `buffer`: dynamically allocated array of `log_task_t *` slots;
- `capacity`: immutable maximum number of queued tasks;
- `head`: slot of the next task to remove;
- `tail`: slot of the next insertion;
- `count`: number of tasks currently stored;
- `mutex`: protects all mutable queue state;
- `not_empty`: condition variable used by waiting consumers;
- `not_full`: condition variable used by waiting producers;
- `closed`: permanent shutdown flag.

The invariants are:

1. `capacity > 0` after successful creation.
2. `head` and `tail` are always less than `capacity`.
3. `count` is in the inclusive range `[0, capacity]`.
4. The logical FIFO sequence occupies `count` slots starting at `head`, wrapping modulo `capacity`.
5. Every occupied slot contains one non-NULL task pointer owned by the queue.
6. All reads and writes of mutable queue state occur while holding `mutex`.
7. `closed` changes from false to true at most once; it is never reopened.

Push and pop update the circular indices in O(1) time. They do not shift other entries.

## Synchronization model

### Mutex

`pthread_mutex_t mutex` protects the buffer slots, indices, count, and closed flag. Each push/pop operation performs its state check and state transition within one critical section. A consumer releases the mutex before processing a popped task; task processing is not performed while holding the queue lock.

### Condition variables

- Producers wait on `not_full` when `count == capacity` and the queue is open.
- Consumers wait on `not_empty` when `count == 0` and the queue is open.
- A single-task push signals `not_empty`; a batch push broadcasts when it inserts multiple tasks so multiple consumers can make progress.
- A single-task pop signals `not_full`; a batch pop broadcasts when it frees multiple slots so blocked producers can recheck capacity.
- Closing broadcasts to both condition variables so all waiters can observe closure.

Waits use `while` loops, not `if` statements. A condition-variable wakeup does not guarantee that the predicate is still true when the thread reacquires the mutex; spurious wakeups are also permitted. `pthread_cond_wait()` atomically releases the mutex while waiting and reacquires it before returning.

### Nonblocking operations

`task_queue_try_push()` returns `TASK_QUEUE_FULL` when the queue is full and open. `task_queue_try_pop()` returns `TASK_QUEUE_EMPTY` when the queue is empty and open. These operations never wait.

### Blocking operations

`task_queue_push()` waits while the queue is full and open. If the queue closes before insertion, it returns `TASK_QUEUE_CLOSED` and the caller retains ownership of the task.

`task_queue_pop()` waits while the queue is empty and open. After closure, it continues returning tasks already queued. It returns `TASK_QUEUE_CLOSED` only when the queue is both closed and empty.

## Batch operations

Batch operations reduce queue synchronization frequency by moving multiple task pointers during one mutex acquisition.

`task_queue_push_batch()` validates the complete input array before locking the queue. The array must contain a positive number of non-NULL, distinct task pointers; distinctness is a caller precondition because checking it inside this performance-oriented API would add quadratic validation work. If the queue is full, the call waits until at least one slot is available or the queue closes. It then inserts `min(task_count, available_slots)` leading entries and returns without waiting for the rest of the batch to fit. A successful partial insertion is reported as `TASK_QUEUE_OK` with the exact count in `submitted_count_out`. The first N entries transfer to queue ownership; later entries remain caller-owned. If closure is observed before any insertion, the function returns `TASK_QUEUE_CLOSED` and reports zero.

`task_queue_pop_batch()` waits until at least one task is available or the queue closes. It then removes `min(max_count, current_queue_size)` tasks and returns immediately; it does not wait to fill the requested batch. This keeps workers from waiting for a full batch and allows short final batches to drain during shutdown. It returns `TASK_QUEUE_CLOSED` only when the queue is closed and empty. All `max_count` output slots must initially be NULL, and the first N populated slots transfer ownership to the caller.

Both functions set their count output to zero before validating the remaining arguments. Validation failures do not transfer ownership or partially modify the queue. Batch insertion and removal preserve FIFO order. When multiple producers call the batch API, each call's actual insertion is atomic under the mutex, although partial calls from separate producers may interleave between calls.

## Shutdown contract

`task_queue_close()` sets `closed` while holding the mutex and broadcasts to both condition variables. It is idempotent: repeated calls leave the queue closed and return success.

A successful push that linearizes before closure remains in the queue and can be drained. A push that observes the closed state fails and leaves task ownership with the caller. Consumers may continue popping tasks after closure until the queue is empty.

The required application shutdown order is:

1. Stop or finish producing new tasks.
2. Join all producer threads so no more pushes can occur.
3. Close the queue (or close earlier to cancel producers that are waiting to push).
4. Join all consumer threads after they drain the remaining tasks and observe closed-and-empty.
5. Destroy the queue.

The queue must not be destroyed while any thread may access it or wait on its condition variables. The caller is responsible for this lifecycle rule; concurrent destruction is not supported.

## Ownership contract

A newly created `log_task_t` is initially owned by its producer/caller.

- Successful `task_queue_try_push()` or `task_queue_push()` transfers ownership to the queue.
- For `task_queue_push_batch()`, the first `submitted_count_out` entries transfer to the queue; all remaining entries stay caller-owned.
- Failed push leaves ownership with the caller, including `TASK_QUEUE_FULL`, `TASK_QUEUE_CLOSED`, and other failures.
- Successful `task_queue_try_pop()` or `task_queue_pop()` transfers ownership to the caller/consumer. That caller must eventually call `destroy_log_task()`.
- For `task_queue_pop_batch()`, the first `popped_count_out` output entries transfer to the caller; unused output slots remain NULL.
- Failed pop transfers no ownership and does not overwrite occupied output pointers.
- `task_queue_destroy()` destroys every task still held by the queue. It does not affect tasks already popped.

A task pointer must not be inserted into the queue more than once. Duplicate insertion would create multiple entries for one allocation and could cause double destruction.

The output pointer passed to `task_queue_create()` must initially point to NULL. The output pointer passed to single-task pop functions must point to NULL; every output slot passed to `task_queue_pop_batch()` must also point to NULL. The API returns `TASK_QUEUE_OUTPUT_NOT_EMPTY` rather than overwrite an existing owner-held pointer.

## Error handling

Allocation-size multiplication is checked before allocating the pointer array. Mutex/condition initialization failures are mapped to memory or synchronization statuses, with already initialized resources cleaned up. Lock and condition-wait errors are reported as `TASK_QUEUE_SYNC_ERROR` where the API can safely return. If an unlock/signal/broadcast failure occurs after queue state has changed, the implementation fails fast (`abort`) rather than return a status that could make task ownership ambiguous.

## Thread-safety boundaries

Concurrent push, pop, close, and size operations are synchronized by the queue mutex and condition variables. `task_queue_capacity()` reads an immutable field and requires the queue object to remain alive. `task_queue_destroy()` is not a concurrent operation: all accessing and waiting threads must have terminated first.

The queue protects its own metadata and task-pointer slots. It does not make a task safe for concurrent mutation after it has been transferred to a consumer. A popped task is owned by that consumer.

## Current limitations

- No fairness guarantee is made about which waiting producer or consumer wakes first.
- The queue is a single-lock design; queue metadata operations are serialized.
- The API does not support reopening a closed queue.
- Application-level producer/worker integration is not yet implemented in `src/main.c`.
