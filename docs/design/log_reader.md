# Log Reader Design

## 1. Purpose and scope

The log reader provides a reusable file-ingestion component for LogForge. It reads one physical line at a time, normalizes the supported line ending, and converts a valid line into an independently owned `log_task_t` using the M1 task API.

The reader remains a reusable library component. The M5.5 application entry point in `src/main.c` invokes it indirectly through the log processor, exposing sequential and parallel file-processing modes through the command-line interface.

## 2. Input format

Each non-binary record uses the M1 format:

```text
timestamp|severity|service|message
```

The parser accepts the uppercase severities `DEBUG`, `INFO`, `WARNING`, and `ERROR`. Field validation and parser limitations are documented in [the log format specification](log_format.md).

The reader removes a trailing LF (`\n`) and, when present immediately before that LF, a CR (`\r`). This supports LF and CRLF files. It does not trim other whitespace or a standalone trailing CR. A final non-empty line without a newline is still read and passed to task creation.

The reader rejects an embedded null byte within the bytes returned by `getline()`. This is necessary because `getline()` reports a byte count while the M1 parser and task API consume null-terminated C strings. The terminating null byte added by `getline()` is not considered embedded input; the reader searches only the `length` bytes reported by `getline()`.

## 3. Public API

The public interface is declared in `include/log_reader.h`:

- `log_reader_open(path, &reader)` opens the input and creates a reader.
- `log_reader_next(reader, &task)` reads one line and returns an independently owned, already-parsed task.
- `log_reader_next_raw(reader, &task)` reads one line and returns an independently owned raw task without validating log syntax. The caller can defer parsing with `parse_log_task_with_status()`.
- `log_reader_line_number(reader)` returns the number of lines consumed.
- `log_reader_close(reader)` releases the reader and its resources.

The reader type is opaque:

```c
typedef struct log_reader log_reader_t;
```

Its members are private to `src/log_reader.c`. Callers cannot directly change the stream, line buffer, capacity, or line counter.

### 3.1 Output-pointer contract

The output pointer passed to `log_reader_open()` must point to a `log_reader_t *` initialized to `NULL`. The function rejects a non-NULL output slot and does not overwrite an existing reader.

Likewise, the output pointer passed to `log_reader_next()` must point to a `log_task_t *` initialized to `NULL`. A non-NULL slot is rejected without consuming a line or overwriting the task. After destroying a returned task, the caller must set its pointer to `NULL` before reusing it as an output slot. The same rule applies to both parsed and raw tasks.

This contract prevents an API call from silently losing the caller's only pointer to an object it still owns.

A typical caller initializes the output slot to `NULL`, handles one returned task, destroys it, and then reuses the slot only after setting it back to `NULL`:

```c
log_task_t *task = NULL;
log_reader_status_t status = log_reader_next(reader, &task);

if (status == LOG_READER_OK) {
    /* Process task->record. */
    destroy_log_task(task);
    task = NULL;
}
```

## 4. Internal state and resource ownership

Each `log_reader_t` owns:

1. One opened `FILE *` stream.
2. The dynamically allocated line buffer managed by `getline()`.
3. The current buffer capacity.
4. A count of lines consumed.

`getline()` may allocate or resize the buffer. The reader reuses that buffer on subsequent reads and releases it in `log_reader_close()`.

Both reader modes copy the line into a trailing task-owned buffer before
returning. The task metadata and copied input share one allocation. Thus, a
later `getline()` call can reuse the reader buffer without invalidating a
previously returned task.

`log_reader_next()` calls `create_log_task_with_status()` and preserves the existing behaviour: malformed log syntax returns `LOG_READER_INVALID_RECORD`.

`log_reader_next_raw()` calls `create_raw_log_task_with_status()` and defers log-syntax validation. A syntactically malformed line is returned as `LOG_READER_OK` with an unparsed task; the caller must parse it later and account for an invalid record if parsing fails. Embedded NUL bytes remain a reader-level error in both modes because the task API operates on null-terminated C strings.

Ownership rules:

| Resource | Owner | Release operation |
|---|---|---|
| File stream | Reader | `log_reader_close()` / `fclose()` |
| `getline()` buffer | Reader | `log_reader_close()` / `free()` |
| Reader structure | Caller owns the returned reader | `log_reader_close()` |
| Parsed or raw task plus its co-allocated input buffer | Caller | `destroy_log_task()` |

Closing a reader does not destroy tasks already returned to the caller. Every successful task returned by `log_reader_next()` must be destroyed separately.

## 5. Reading and status behaviour

`log_reader_next()` and `log_reader_next_raw()` each read exactly one line per call, except when rejected before reading because arguments are invalid or the output slot is already occupied.

| Status | Meaning | Was a line consumed? |
|---|---|---:|
| `LOG_READER_OK` | A task was created successfully. For `log_reader_next_raw()`, syntax may still be invalid. | Yes |
| `LOG_READER_EOF` | The stream reached end of file. | No |
| `LOG_READER_INVALID_ARGUMENT` | Invalid reader/output arguments or an occupied output slot. | No |
| `LOG_READER_NO_MEMORY` | Reader allocation, `getline()` buffer allocation, or combined task-and-buffer allocation failed. | Depends on the failure point: open-time allocation consumes no line; `getline()` failure may not produce a complete line; task allocation failure happens after a line was read. |
| `LOG_READER_IO_ERROR` | The stream reported a read error or an otherwise unclassified read failure. | Not necessarily. |
| `LOG_READER_INVALID_RECORD` | With `log_reader_next()`, the record was malformed or contained an embedded null byte. With `log_reader_next_raw()`, this status is used for embedded null bytes; malformed syntax is deferred. | Yes |

The reader increments its line counter whenever `getline()` returns a line. Therefore the counter includes malformed records and records rejected for embedded null bytes. It does not increase when EOF or a read error is returned without a line.

The reader uses `create_log_task_with_status()` to distinguish malformed input from task allocation failures. A malformed record returns `LOG_READER_INVALID_RECORD`; allocation failures return `LOG_READER_NO_MEMORY`. `LOG_READER_TASK_CREATION_FAILED` remains as a compatibility alias for `LOG_READER_INVALID_RECORD`. Embedded null bytes are detected by the reader and return `LOG_READER_INVALID_RECORD`.

At EOF, `log_reader_next()` returns `LOG_READER_EOF`. Repeated calls after EOF continue to return EOF unless the reader is otherwise modified (the public API provides no rewind operation).

## 6. Error handling and cleanup

`log_reader_open()` validates its arguments, allocates a zero-initialized reader with `calloc()`, and opens the file. If the reader allocation fails, it returns `LOG_READER_NO_MEMORY` without changing the caller's output pointer. If opening fails, it releases the allocated reader and returns `LOG_READER_OPEN_FAILED`.

`log_reader_next()` sets `errno` to zero before calling `getline()`. On a `-1` result, it first checks for `ENOMEM`, then the stream error indicator, then the EOF indicator. This distinguishes a `getline()` buffer allocation failure from normal EOF and stream errors. After a line is read, the combined task-and-buffer allocation can also fail
with `LOG_TASK_NO_MEMORY`; the reader maps that status to
`LOG_READER_NO_MEMORY` and leaves `task_out` unchanged.

A malformed record is consumed and reported, but does not permanently stop the reader. The caller may call `log_reader_next()` again to request the following line.

`log_reader_close(NULL)` is safe. The close function releases the stream, line buffer, and reader structure. Its current `void` interface does not report a possible `fclose()` error.

## 7. Thread-safety

A single reader instance is not safe for concurrent calls. `log_reader_next()` mutates the stream position, reusable line buffer, and line counter. Use one reader instance from one reading thread, or provide external synchronization if an application has a compelling reason to share it.

The parallel architecture uses one producer/reader and transfers independently owned tasks to a bounded queue. Worker threads process tasks; they do not concurrently call either `log_reader_next()` or `log_reader_next_raw()` on the producer's reader.

## 8. Complexity and limitations

For a line of `n` bytes, reading and embedded-null validation are O(n); task creation copies the line in O(n), and parsed-task creation additionally parses it in O(n). The reader retains a reusable buffer sized for the largest line it has encountered until it is closed. Each successful task allocates one block containing its task object and copied input buffer.

Current limitations:

- The parser validates that required fields are non-empty and that severity is supported, but it does not validate timestamp syntax.
- The reader does not impose a maximum line length; memory availability bounds the practical maximum.
- The reader does not expose detailed `errno` values or file-close errors.
- The reader is a component API and is not yet wired into `src/main.c`.


## Borrowed line access

`log_reader_next_line()` exposes the reader's current line buffer without
constructing a `log_task_t`. The returned pointer is borrowed and becomes
invalid or changes on the next reader call. This lets a caller copy the line
into an independently managed reusable task slot before advancing the reader.
The function retains line counting, line-ending normalization, embedded-NUL
rejection, EOF and I/O error semantics of the task-producing reader APIs.
