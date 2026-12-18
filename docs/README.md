# Documentation Index

## Design

- [Log format specification](design/log_format.md)
- [Log parser design](design/log_parser.md)
- [Log task and memory ownership](design/log_task_ownership.md)
- [Log reader design](design/log_reader.md)
- [Task queue design — M3.2 sequential implementation](design/task_queue.md)

## Testing

- [M1 test plan](testing/m1_test_plan.md)
- [M2 test plan](testing/m2_test_plan.md)
- [M3.2 task queue test plan](testing/task_queue_test_plan.md)

## Architecture decisions

- [ADR-001: In-place parsing](decisions/ADR-001-in-place-parsing.md)
- [ADR-002: Task-owned input buffer](decisions/ADR-002-task-owned-input-buffer.md)
- [ADR-003: Dynamic file reader](decisions/ADR-003-dynamic-file-reader.md)

The M3.2 queue is sequential and not thread-safe. Documentation for mutex synchronization, condition variables, worker threads, statistics, and performance methodology will be added as those components are designed and implemented. This avoids documenting planned behaviour as though it already exists.
