# M1 Test Plan: Log Parsing and Task Management

## 1. Purpose

This plan describes how to verify the M1 parser and dynamic task-management components. Tests should cover successful parsing, malformed records, null arguments, independent task storage, cleanup, and memory safety.

## 2. Test environment

- Linux
- GCC with C11 support
- Repository root as the working directory
- Compiler warnings enabled
- AddressSanitizer and UndefinedBehaviorSanitizer available for sanitizer runs

## 3. Build and execute tests

### Parser tests

```bash
gcc -Wall -Wextra -Wpedantic -Werror -std=c11 \
    -Iinclude src/log_parser.c tests/test_log_parser.c \
    -o /tmp/test_log_parser
/tmp/test_log_parser
```

### Task tests

```bash
gcc -Wall -Wextra -Wpedantic -Werror -std=c11 \
    -Iinclude src/log_parser.c src/log_task.c tests/test_log_task.c \
    -o /tmp/test_log_task
/tmp/test_log_task
```

### Task tests with sanitizers

```bash
gcc -Wall -Wextra -Wpedantic -std=c11 -g \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -Iinclude src/log_parser.c src/log_task.c tests/test_log_task.c \
    -o /tmp/test_log_task_asan
/tmp/test_log_task_asan
```

A successful sanitizer run should complete without AddressSanitizer or UndefinedBehaviorSanitizer diagnostics. Sanitizer success does not replace functional tests.

## 4. Current test cases

The test source files introduced for M1 should cover the following cases. The status column distinguishes coverage present in the current proposed test snippets from additional coverage recommended before calling M1 complete.

| ID | Component | Scenario | Expected result | Coverage status |
|---|---|---|---|---|
| PAR-01 | Parser | Valid ERROR record | Return 0 and populate all fields | Included |
| PAR-02 | Parser | No delimiters / too few delimiters | Return -1 | Included |
| PAR-03 | Parser | Empty timestamp | Return -1 | Included |
| PAR-04 | Parser | Empty severity | Return -1 | Included |
| PAR-05 | Parser | Empty service | Return -1 | Included |
| PAR-06 | Parser | Empty message | Return -1 | Included |
| PAR-07 | Parser | Unsupported severity (`TRACE`) | Return -1 | Included |
| PAR-08 | Parser | Null input | Return -1 | Included |
| PAR-09 | Parser | Null output record | Return -1 | Included |
| PAR-10 | Parser | Each supported severity | Return 0 and map to correct enum | Recommended addition |
| PAR-11 | Parser | Message contains additional `|` characters | Preserve them as message content | Recommended addition |
| PAR-12 | Parser | Newline at end of input | Preserve newline in message under current behaviour | Recommended addition |
| TASK-01 | Task | Valid input | Return non-null task with correct fields | Included |
| TASK-02 | Task | Caller changes original input after creation | Task's copied data remains unchanged | Included |
| TASK-03 | Task | Invalid input | Return NULL and release allocations | Included |
| TASK-04 | Task | Null input | Return NULL | Included |
| TASK-05 | Task | Destroy null task | Return safely | Included |
| TASK-06 | Task | Repeated create/destroy cycles | No sanitizer-detected invalid access or leaks | Recommended addition |
| TASK-07 | Task | Allocation-failure paths | Return NULL and release earlier allocations | Requires allocator-failure test support |

## 5. Expected functional output

The valid parser test should demonstrate the equivalent of:

```text
Timestamp: 2026-12-17 17:20:00
Severity:  ERROR
Service:   storage
Message:   Disk almost full
```

The test executables should report that all included tests passed.

## 6. Manual verification checklist

- [ ] Parser test compiles with `-Wall -Wextra -Wpedantic -Werror`.
- [ ] Parser test passes.
- [ ] Task test compiles with warnings treated as errors.
- [ ] Task test passes.
- [ ] Task sanitizer test completes without diagnostics.
- [ ] Recommended parser edge cases have been added or explicitly deferred.
- [ ] `git diff --check` reports no whitespace errors.
- [ ] Documentation matches the implemented behaviour.

## 7. Test-result recording

Do not mark a test as passed in a committed report until it has actually been executed. Record the compiler command, environment, result, and any relevant diagnostics when a milestone is reviewed. This document is a test plan; it does not claim that the tests have already been run.
