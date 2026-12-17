# Log Task and Memory Ownership

## Purpose

This document describes how LogForge creates, represents,
and destroys dynamically allocated log-processing tasks.

## Data Structures

### log_record_t

Represents the parsed contents of a log record.

Its string members point into an input buffer and do not
independently own memory.

### log_task_t

Contains:

- A dynamically allocated input buffer.
- A parsed log_record_t structure.

The task owns the input buffer.

## Memory Allocation

Task creation performs two allocations:

1. Allocation of the log_task_t structure.
2. Allocation of the input buffer.

The input is copied into the buffer using memcpy().

The parser modifies the copied buffer in place.

## Ownership Lifecycle

| Stage | Owner |
|---|---|
| Before creation | No task exists |
| After successful creation | Caller |
| After successful queue insertion | Queue |
| After dequeue | Worker |
| After processing | Worker destroys task |

If queue insertion fails, ownership remains with the caller.

## Destruction

destroy_log_task() releases:

1. The input buffer.
2. The log_task_t structure.

Individual record fields must not be freed because they
point into the same input buffer.

## Error Handling

Task creation returns NULL when:

- Input is NULL.
- Memory allocation fails.
- Parsing fails.

Any allocations made before a failure are released.

## Current Limitations

- Input must be a valid null-terminated C string.
- Input must contain one log record without a trailing newline.
- Severity comparisons are case-sensitive.
- File reading is not implemented yet.
- Queue integration is not implemented yet.