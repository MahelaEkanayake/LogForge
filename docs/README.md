# Documentation Index

## Design

- [Log format specification](design/log_format.md)
- [Log parser design](design/log_parser.md)
- [Log task and memory ownership](design/log_task_ownership.md)
- [Log reader design](design/log_reader.md)
- [Bounded task queue design — M3](design/task_queue.md)

## Testing

- [M1 test plan](testing/m1_test_plan.md)
- [M2 test plan](testing/m2_test_plan.md)
- [M3 task queue test plan](testing/task_queue_test_plan.md)

## Architecture decisions

- [ADR-001: In-place parsing](decisions/ADR-001-in-place-parsing.md)
- [ADR-002: Task-owned input buffer](decisions/ADR-002-task-owned-input-buffer.md)
- [ADR-003: Dynamic file reader](decisions/ADR-003-dynamic-file-reader.md)
- [ADR-004: Mutex- and condition-variable-based task queue](decisions/ADR-004-blocking-task-queue.md)

The M3 queue is thread-safe for its documented push, pop, close, and size operations. Queue destruction still requires the caller to ensure that all threads using the queue have terminated. The queue is a standalone component; integration with the application entry point and a full worker pool is future work.
