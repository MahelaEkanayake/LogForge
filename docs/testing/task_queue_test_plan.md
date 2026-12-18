# Task Queue Test Plan — M3.2

## Scope

This plan verifies the sequential bounded FIFO queue implemented in `src/task_queue.c`. It does not verify concurrent access; the M3.2 queue is explicitly not thread-safe.

## Test cases

| Test | Behaviour verified |
|---|---|
| Queue creation and invalid arguments | Zero capacity, NULL output, allocation-size overflow, successful creation, and occupied output-pointer rejection |
| Empty pop and output-pointer contract | Empty status, invalid arguments, caller-owned output pointer is not overwritten |
| FIFO, full queue, and circular wraparound | Full status, failed-push ownership remains with caller, FIFO removal order after tail wraps |
| Destroy pending tasks after wraparound | Queue destruction releases every task still owned by the queue even when logical contents span the end and beginning of the array |

## Build and run

```bash
make clean
make
make test
```

## Run with AddressSanitizer and UndefinedBehaviorSanitizer

```bash
make test-sanitize
```

The Makefile compiles test binaries with `-Werror` and `-UNDEBUG`, ensuring warnings are treated as errors and test assertions remain enabled. Sanitizer builds use AddressSanitizer and UndefinedBehaviorSanitizer with leak detection enabled at execution.

## Ownership properties under test

- A successful push transfers ownership to the queue.
- A failed push leaves ownership with the caller.
- A successful pop transfers ownership to the caller.
- A rejected occupied output pointer is not overwritten.
- Queue destruction destroys tasks still in the queue.
- Tasks popped by the caller are not destroyed by the queue.

## Deferred verification

Thread-safety, simultaneous producers and consumers, blocking behaviour, condition-variable wakeups, shutdown, and ThreadSanitizer tests are deferred until the synchronized queue implementation is introduced in a later M3 stage.
