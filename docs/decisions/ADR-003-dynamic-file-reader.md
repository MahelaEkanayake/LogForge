# ADR-003: Use a `getline()`-based opaque file reader

- **Status:** Accepted for M2
- **Date:** 2026-12-18
- **Decision owners:** LogForge project

## Context

M2 needs to read records whose lengths are not known in advance. A fixed-size line buffer would impose an arbitrary record limit or require additional logic to assemble lines split across multiple reads. The reader must also integrate with M1's task-owned input-buffer model so that later reads cannot overwrite tasks already returned to the caller.

## Decision

Use the POSIX `getline()` function with a dynamically managed buffer owned by a private, opaque `log_reader_t` structure. The reader reads one line per `log_reader_next()` call, validates the bytes returned by `getline()`, removes LF or CRLF line endings, and calls `create_log_task()` to create an independent task copy.

The public header exposes only the opaque reader type and its open, next, line-count, and close operations. Each reader instance is intended to be used by one reading thread.

Output-pointer arguments must point to NULL-initialized slots. The API rejects occupied slots instead of overwriting a reader or task that the caller still owns.

## Consequences

### Benefits

- Supports variable-length log lines without a fixed application-level line buffer.
- Reuses the reader's buffer between reads.
- Preserves returned task data because M1 copies each line into task-owned storage.
- Hides stream and buffer implementation details behind an opaque type.
- Exposes separate statuses for EOF, invalid arguments, open failures, buffer allocation failures, I/O errors, and task creation/rejection failures.

### Costs and constraints

- `getline()` is POSIX rather than ISO C, so the implementation requires a POSIX environment and feature-test macro.
- The reader retains a buffer large enough for its largest line until closed.
- Each successful task currently incurs one combined task-and-input allocation performed by `create_log_task()`.
- One reader instance cannot be used concurrently without external synchronization.
- The M1 task API does not distinguish malformed input from allocation failure, so the reader cannot report those causes separately.

## Alternatives considered

1. **Fixed-size `fgets()` buffer:** rejected for the initial reader because it would impose a record-size limit or require a more involved line-assembly state machine.
2. **Manual `read()` loop:** offers low-level control but would add buffering, partial-line, and error-handling code before it is needed by the project.
3. **Memory-mapped input:** deferred because it adds mapping and lifetime considerations without being necessary for the initial file-ingestion milestone.

## Revisit when

Revisit this decision if portability beyond POSIX systems becomes a requirement, profiling shows `getline()` or per-task copying to be a bottleneck, or a different ingestion source requires a shared byte-stream abstraction.
