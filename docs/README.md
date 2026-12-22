# Documentation Index

## Design

- [Log format specification](design/log_format.md)
- [Log parser design](design/log_parser.md)
- [Log task and memory ownership](design/log_task_ownership.md)
- [Log reader design](design/log_reader.md)
- [Bounded task queue design — M3](design/task_queue.md)
- [Worker pool design — M4/M8.5.3](design/worker_pool.md)
- [Worker pool custom task release — M8.5.8.6](design/worker_pool_release.md)
- [Log processor design — M5/M6/M8.5.4](design/log_processor.md)
- [Per-worker statistics design — M6](design/log_stats.md)
- [Per-service statistics design — M6.3](design/service_statistics.md)
- [Service error ranking design — M6.4](design/service_ranking.md)
- [Command-line interface design](design/cli.md)
- [Benchmark methodology — M8/M8.5.7.3](design/benchmark_methodology.md)
- [Parallel parsing architecture — M8.5.7](design/parallel_parsing.md)
- [Reusable task pool design — M8.5.8.5](design/task_pool.md)

## Testing

- [M1 test plan](testing/m1_test_plan.md)
- [M2 test plan](testing/m2_test_plan.md)
- [M3 task queue test plan](testing/task_queue_test_plan.md)
- [M4/M8.5.3/M8.5.8.6 worker pool test plan](testing/worker_pool_test_plan.md)
- [M5 log processor test plan](testing/log_processor_test_plan.md)
- [M8.5.4 batch-enabled processor test plan](testing/batched_processor_test_plan.md)
- [Benchmark harness, batch matrix, and worker-parsing test plan](testing/benchmark_test_plan.md)
- [M8.5.7 parallel parsing test plan](testing/parallel_parsing_test_plan.md)
- [M8.5.8.5 reusable task pool test plan](testing/task_pool_test_plan.md)
- [CLI integration test plan](testing/cli_test_plan.md)
- [High-cardinality statistics test plan — M6.3.6](testing/high_cardinality_test_plan.md)
- [Service error ranking test plan — M6.4](testing/service_ranking_test_plan.md)

## Architecture decisions

- [ADR-001: In-place parsing](decisions/ADR-001-in-place-parsing.md)
- [ADR-002: Task-owned input buffer](decisions/ADR-002-task-owned-input-buffer.md)
- [ADR-003: Dynamic file reader](decisions/ADR-003-dynamic-file-reader.md)
- [ADR-004: Mutex- and condition-variable-based task queue](decisions/ADR-004-blocking-task-queue.md)
- [ADR-005: POSIX worker pool built on the bounded task queue](decisions/ADR-005-worker-pool.md)

M8.5.2 adds blocking batch insertion and removal to the bounded queue. M8.5.3 integrates worker-side batch removal and producer-side batch submission into the worker pool while retaining the original single-task APIs. M8.5.4 integrates producer-side batch collection and submission through `log_processor_run_parallel_batched()` while retaining the original sequential and single-task parallel APIs. M8.5.5 adds benchmark-harness support for sequential, legacy single-task parallel, and batch-enabled parallel processing, plus a repeatable batch-size matrix for sizes 1, 8, 16, 32, and 64. The experiment determines whether batching improves end-to-end performance; correctness tests alone do not establish a speedup. M8.5.7 begins a separate raw-task and deferred-parsing path while preserving the existing parsed-task APIs. M8.5.7.1 adds independently owned raw tasks and `log_reader_next_raw()`. M8.5.7.2 adds `log_processor_run_parallel_batched_parsing()`, which submits raw batches and parses each task on its owning worker; invalid records are counted atomically and skipped before callbacks and statistics. Performance comparison is a separate follow-up and no speedup is assumed. M8.5.8.2 changes task storage to one contiguous allocation containing task metadata and the copied input buffer, retaining the existing task ownership API while halving task-construction allocator calls. The M3 queue and M4 worker pool are independently tested reusable components. The M5 log processor connects the M2 reader to sequential callback processing and the M4 worker pool for parallel callback processing. M5.4 error-path coverage includes allocation failure at each processor initialization boundary, ownership-preserving submission failures, worker errors, cleanup retries, and deterministic error-precedence regression. M5.5 connects the processor to the application CLI. M6.1 adds checked statistics primitives; M6.2 integrates worker-local severity counters; M6.3 adds worker-owned service tables, post-shutdown service aggregation, result ownership, CLI service summaries, and high-cardinality stress validation (M6.3.6). The dedicated M6.3.6 test processes 4,096 distinct service names plus 128 shared-service records in both sequential and parallel modes. M6.4 adds a read-only ranking API for ERROR-bearing services and a top-five CLI summary, with explicit borrowed-pointer ownership and deterministic tie-breaking. Queue and pool destruction require the caller to ensure that no other thread can still access the object.

M8.5.8.5 adds a bounded reusable task pool with lazy, retained input buffers, blocking batch acquisition, all-or-nothing batch release (including pre-commit synchronization failure), and busy-destruction protection. M8.5.8.6 adds optional, all-or-nothing batch-release callbacks to the worker pool while retaining legacy `destroy_log_task()` behaviour for existing constructors. Release-enabled shutdown retries failed batches and returns accepted tasks left in the closed queue through the configured callback. M8.5.8.7 integrates the task pool into a new worker-parsed processor API. The producer copies borrowed reader lines into reusable slots; workers parse and process them, then return completed batches to the pool. Existing processor entry points retain their previous allocation paths. The integration is covered by normal, ASan/UBSan, and ThreadSanitizer tests. No performance improvement is claimed until the dedicated benchmark comparison is complete.

- [Reusable task-pool processor integration](design/task_pool_processor.md)
- [Reusable task-pool processor test plan](testing/task_pool_processor_test_plan.md)
