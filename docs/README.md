# Documentation Index

## Design

- [Log format specification](design/log_format.md)
- [Log parser design](design/log_parser.md)
- [Log task and memory ownership](design/log_task_ownership.md)
- [Log reader design](design/log_reader.md)
- [Bounded task queue design — M3](design/task_queue.md)
- [Worker pool design — M4](design/worker_pool.md)
- [Log processor design — M5/M6](design/log_processor.md)
- [Per-worker statistics design — M6](design/log_stats.md)
- [Per-service statistics design — M6.3](design/service_statistics.md)
- [Command-line interface design — M5.5](design/cli.md)

## Testing

- [M1 test plan](testing/m1_test_plan.md)
- [M2 test plan](testing/m2_test_plan.md)
- [M3 task queue test plan](testing/task_queue_test_plan.md)
- [M4 worker pool test plan](testing/worker_pool_test_plan.md)
- [M5 log processor test plan](testing/log_processor_test_plan.md)
- [CLI integration test plan — M5.5](testing/cli_test_plan.md)

## Architecture decisions

- [ADR-001: In-place parsing](decisions/ADR-001-in-place-parsing.md)
- [ADR-002: Task-owned input buffer](decisions/ADR-002-task-owned-input-buffer.md)
- [ADR-003: Dynamic file reader](decisions/ADR-003-dynamic-file-reader.md)
- [ADR-004: Mutex- and condition-variable-based task queue](decisions/ADR-004-blocking-task-queue.md)
- [ADR-005: POSIX worker pool built on the bounded task queue](decisions/ADR-005-worker-pool.md)

The M3 queue and M4 worker pool are independently tested reusable components. The M5 log processor connects the M2 reader to sequential callback processing and the M4 worker pool for parallel callback processing. M5.4 error-path coverage includes allocation failure at each processor initialization boundary, ownership-preserving submission failures, worker errors, cleanup retries, and deterministic error-precedence regression. M5.5 connects the processor to the application CLI. M6.1 adds checked statistics primitives; M6.2 integrates worker-local severity counters and post-shutdown aggregation into sequential and parallel processing. Per-service analytics and CLI presentation of aggregate statistics remain later M6 stages. Queue and pool destruction require the caller to ensure that no other thread can still access the object.
