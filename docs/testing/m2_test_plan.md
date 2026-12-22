# M2 Test Plan: File Reader and Dynamic Input Handling

## 1. Purpose

This plan covers the M2 `log_reader` component and its integration with the M1 parser and task ownership implementation. It records the current functional cases and the repository-wide build/test commands.

## 2. Test environment

- Linux with a POSIX.1-2008-compatible `getline()` implementation.
- GCC or a compatible C11 compiler.
- GNU Make.
- AddressSanitizer and UndefinedBehaviorSanitizer support for `make test-sanitize`.

The test helper uses POSIX temporary-file functions (`mkstemp`, `fdopen`, and `unlink`).

## 3. Test inventory

The current reader test executable is `tests/test_log_reader.c`.

| ID | Scenario | Expected result | Status |
|---|---|---|---|
| RDR-01 | NULL/empty path and NULL output argument | `LOG_READER_INVALID_ARGUMENT`; no reader returned | Implemented |
| RDR-02 | Nonexistent input path | `LOG_READER_OPEN_FAILED`; output remains NULL | Implemented |
| RDR-03 | Empty file and repeated reads after EOF | Reads return `LOG_READER_EOF`; line count remains zero | Implemented |
| RDR-04 | Valid, invalid, then valid record | Invalid line is consumed; later valid record can still be read | Implemented |
| RDR-05 | Retain earlier task while reading later lines | Earlier task data remains unchanged | Implemented |
| RDR-06 | Final record has no trailing newline | Final record is returned successfully | Implemented |
| RDR-07 | Embedded null byte in a physical line | Line is rejected; next line can still be read | Implemented |
| RDR-08 | CRLF input | Both CR and LF are removed from the returned record | Implemented |
| RDR-09 | Long record (5,000-character message) | Full record is read and preserved | Implemented |
| RDR-10 | NULL reader and NULL output arguments | `LOG_READER_INVALID_ARGUMENT`; NULL close is safe | Implemented |
| RDR-11 | `log_reader_open()` receives an occupied output slot | Returns invalid argument and preserves existing reader pointer | Implemented |
| RDR-12 | `log_reader_next()` receives an occupied output slot | Returns invalid argument, preserves task pointer, and does not consume a line | Implemented |
| RDR-13 | Reader-structure `calloc()` fails in `log_reader_open()` | Returns `LOG_READER_NO_MEMORY`; output remains NULL; a later open succeeds | Implemented |
| RDR-14 | `getline()` reports `ENOMEM` | Returns `LOG_READER_NO_MEMORY`; output remains NULL; retry can read the line | Implemented |
| RDR-15 | Combined task-and-input allocation fails during `log_reader_next()` | Returns `LOG_READER_NO_MEMORY`; output remains NULL and no partial task is leaked | Implemented |
| RDR-16 | Returned task uses one contiguous task-plus-buffer allocation | `task->buffer` points to the trailing storage and `destroy_log_task()` releases it with one `free()` | Implemented |

The M1 parser and task suites are also run by the unified targets to provide regression coverage across the reader's dependencies.

## 4. Build and run

From the repository root:

```bash
make clean
make
make test
```

`make test` builds and runs the parser, task, reader, queue, worker-pool, and processor test suites. All test executables are placed under the ignored `build/tests/` directory.

## 5. Sanitizer verification

Run:

```bash
make test-sanitize
```

This builds and executes the repository test suites with AddressSanitizer and UndefinedBehaviorSanitizer. Leak detection is enabled through `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1`.

A successful run must finish with `All sanitizer tests passed.` and must not report memory leaks, invalid memory accesses, or undefined behaviour.

## 6. Resource ownership checks

The reader tests verify separate lifetimes for:

- The reader-owned `FILE *` and `getline()` buffer.
- Each caller-owned task allocation, including its co-located copied input buffer.

The recovery test retains the first task while the reader consumes an invalid line and a later valid line. It then destroys each task separately and closes the reader. The output-pointer contract test verifies that calls do not overwrite an output slot that still owns a reader or task.

## 7. Limitations and deferred coverage

- Stream I/O failure is covered by the log processor integration tests; the standalone reader suite focuses on reader allocation and record handling.
- Timestamp syntax validation is outside the parser's current scope.
- Concurrent use of one reader instance is unsupported and is not tested; each reader is intended to have one reading thread.
- Fault injection is performed at the allocation/API boundaries with GNU ld `--wrap`; it does not attempt to exhaust system memory or force a particular libc allocator implementation to fail internally.

## 8. Verification record

The M5.4.4.2 allocation-failure regression was executed on 2026-12-20:

| Verification | Result |
|---|---|
| `make test` | All repository test suites passed, including reader allocation-failure cases |
| `make test-sanitize` | All suites passed with AddressSanitizer and UndefinedBehaviorSanitizer |
| `make test-tsan` | All ThreadSanitizer suites passed |
| `make all` | Application compiled successfully |

The verification record should be refreshed whenever source, tests, or build rules change.
