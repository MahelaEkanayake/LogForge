# Task Queue Test Plan — M3.4

## Scope

This plan verifies the bounded FIFO queue in `src/task_queue.c`, including mutex protection, blocking operations, condition-variable wakeups, closure, draining, ownership transfer, and concurrent producer/consumer operation.

## Sequential and blocking test cases

`tests/test_task_queue.c` contains the following test groups:

| Test group | Behaviour verified |
|---|---|
| Creation, invalid arguments, and close behaviour | Zero capacity, NULL outputs, capacity overflow, occupied output pointer, size argument validation, immutable capacity, idempotent close, push rejection after close, closed-and-empty pop |
| Nonblocking operations and ownership | Invalid arguments, NULL task rejection, empty pop, occupied output-pointer protection, queue close and destruction |
| FIFO, full queue, and circular wraparound | Full status, caller retains ownership after failed push, FIFO order across wraparound, empty status |
| Destruction with pending tasks | Queue destruction releases tasks that remain queue-owned after wraparound |
| Blocking consumer wakeup | Consumer waits on an empty queue and receives a task after a producer inserts it |
| Blocking producer wakeup | Producer waits on a full queue and completes insertion after a consumer frees a slot |
| Close wakes consumer | Closing an empty queue wakes a waiting consumer, which returns `TASK_QUEUE_CLOSED` |
| Close wakes producer and drains queue | Closing a full queue wakes a waiting producer; failed insertion leaves task caller-owned; consumers can drain queued work after close and then observe closed-and-empty |

The blocking wakeup tests use a separate start gate and a short scheduling delay to exercise the wait paths. Repeated concurrent stress testing supplements these targeted tests.

## Concurrent stress test

`tests/test_task_queue_concurrent.c` runs:

- 4 producer threads;
- 4 consumer threads;
- 1,500 tasks per producer (6,000 total);
- queue capacity 31;
- blocking `task_queue_push()` and `task_queue_pop()`;
- unique task IDs validated through an atomic `seen[]` array;
- graceful closure after producers finish, followed by consumer draining and joining.

The test fails if a task is lost, duplicated, malformed, left queued, or if a worker encounters an unexpected queue status. It also checks that every task ID was consumed exactly once.

## Build and run

```bash
make clean
make
make test
```

`make test` runs the parser, task, reader, sequential/blocking queue, and concurrent queue suites.

## AddressSanitizer and UndefinedBehaviorSanitizer

```bash
make test-sanitize
```

The target builds all five suites with AddressSanitizer and UndefinedBehaviorSanitizer, keeps assertions enabled with `-UNDEBUG`, and enables leak detection during execution.

## ThreadSanitizer

```bash
make test-tsan
```

ThreadSanitizer is built separately from AddressSanitizer. The target runs the concurrent producer/consumer stress test.

## Additional stress repetition

The concurrent test can be repeated with:

```bash
for i in $(seq 1 20); do
    ./build/tests/test_task_queue_concurrent || exit 1
done
```

## Ownership properties under test

- Successful push transfers ownership to the queue.
- Failed push leaves ownership with the caller.
- Successful pop transfers ownership to the consumer.
- A rejected occupied output pointer is not overwritten.
- Closing the queue does not discard tasks already queued.
- Queue destruction releases tasks still owned by the queue.
- Consumers release tasks after processing them.

## Verification record

The M3.4 implementation was verified in the Linux build environment used to prepare this repository snapshot:

- `make clean && make` — passed.
- `make test` — all five test suites passed.
- `make test-sanitize` — all five test suites passed with no reported sanitizer or leak errors.
- `make test-tsan` — concurrent stress test passed without a reported data race.
- 20 repeated concurrent stress runs — passed; each run consumed all 6,000 tasks.

These results describe the verification run used to prepare this snapshot. Re-run the commands on the target development machine before committing or releasing it.
