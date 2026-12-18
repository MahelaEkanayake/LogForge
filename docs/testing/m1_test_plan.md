# M1 Test Plan: Log Parsing and Task Management

## 1. Purpose

This plan describes how to verify the M1 parser and dynamic task-management components. Tests cover successful parsing, malformed records, null arguments, independent task storage, cleanup, and memory safety. Additional recommended cases are identified separately from tests already present in the test source files.

## 2. Test environment

- Linux
- GCC with C11 support
- Repository root as the working directory
- Compiler warnings enabled, with warnings treated as errors
- AddressSanitizer and UndefinedBehaviorSanitizer available for sanitizer runs

## 3. Build and execute tests

The repository now provides unified regression targets. From the repository root, use `make test` to build and run the parser, task, and reader suites, or `make test-sanitize` to run all three with AddressSanitizer and UndefinedBehaviorSanitizer. The isolated commands below remain available when only the M1 parser or task suite needs to be run.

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

### Parser tests with AddressSanitizer and UndefinedBehaviorSanitizer

```bash
gcc -Wall -Wextra -Wpedantic -Werror -std=c11 \
    -g -fsanitize=address,undefined \
    -fno-omit-frame-pointer \
    -Iinclude src/log_parser.c tests/test_log_parser.c \
    -o /tmp/test_log_parser_san

ASAN_OPTIONS=detect_leaks=1 /tmp/test_log_parser_san
```

### Task tests with AddressSanitizer and UndefinedBehaviorSanitizer

```bash
gcc -Wall -Wextra -Wpedantic -Werror -std=c11 \
    -g -fsanitize=address,undefined \
    -fno-omit-frame-pointer \
    -Iinclude src/log_parser.c src/log_task.c tests/test_log_task.c \
    -o /tmp/test_log_task_san

ASAN_OPTIONS=detect_leaks=1 /tmp/test_log_task_san
```

A successful sanitizer run should complete without AddressSanitizer, UndefinedBehaviorSanitizer, or leak-detection diagnostics. Sanitizer success does not replace functional tests.

## 4. Current test coverage

The following table summarizes the tests implemented in the current M1 test files and identifies additional cases recommended for future coverage.

| ID | Component | Scenario | Expected result | Implementation status |
|---|---|---|---|---|
| PAR-01 | Parser | Valid ERROR record | Return 0 and populate all fields | Implemented |
| PAR-02 | Parser | Input with no delimiters | Return -1 | Implemented |
| PAR-03 | Parser | Empty timestamp | Return -1 | Implemented |
| PAR-04 | Parser | Empty severity | Return -1 | Implemented |
| PAR-05 | Parser | Empty service | Return -1 | Implemented |
| PAR-06 | Parser | Empty message | Return -1 | Implemented |
| PAR-07 | Parser | Unsupported severity (`TRACE`) | Return -1 | Implemented |
| PAR-08 | Parser | Null input | Return -1 | Implemented |
| PAR-09 | Parser | Null output record | Return -1 | Implemented |
| PAR-10 | Parser | Each supported severity | Return 0 and map to the correct enum | Recommended addition |
| PAR-11 | Parser | Input with one or two delimiters | Return -1 | Recommended addition |
| PAR-12 | Parser | Message contains additional `|` characters | Preserve them as message content | Recommended addition |
| PAR-13 | Parser | Newline at end of input | Preserve newline in message under current behaviour | Recommended addition |
| PAR-14 | Parser | `log_level_name()` for supported and invalid enum values | Return the corresponding name or `UNKNOWN` | Recommended addition |
| TASK-01 | Task | Valid input | Return non-null task with correct fields | Implemented |
| TASK-02 | Task | Caller changes original input after creation | Task's copied data remains unchanged | Implemented |
| TASK-03 | Task | Invalid input | Return NULL and release allocations | Implemented |
| TASK-04 | Task | Null input | Return NULL | Implemented |
| TASK-05 | Task | Destroy null task | Return safely | Implemented |
| TASK-06 | Task | Repeated create/destroy cycles | No sanitizer-detected invalid access or leaks | Recommended addition |
| TASK-07 | Task | Allocation-failure paths | Return NULL and release earlier allocations | Not directly tested; requires allocator-failure test support |

The current parser tests exercise the ERROR severity. The other supported severity values and `log_level_name()` are not directly covered by dedicated assertions yet. The invalid-record test includes an input with no delimiters, but does not separately exercise every insufficient-delimiter count. These additional parser cases, plus embedded-message delimiters and newline behaviour, are explicitly deferred as non-blocking coverage improvements for a later test-expansion step. Repeated create/destroy cycles are also deferred. Allocation-failure injection is not included because the current tests do not provide an allocator-injection mechanism.

## 5. Expected functional output

The valid parser test should demonstrate the equivalent of:

```text
Timestamp: 2026-12-17 17:20:00
Severity:  ERROR
Service:   storage
Message:   Disk almost full
```

The test executables should report that all included tests passed.

## 6. Verification record

The following verification was reported as completed on 2026-12-18 in the project development environment:

| Verification | Result |
|---|---|
| Parser test, strict compilation (`-Wall -Wextra -Wpedantic -Werror`) | Passed |
| Task test, strict compilation (`-Wall -Wextra -Wpedantic -Werror`) | Passed |
| Parser test with AddressSanitizer and UndefinedBehaviorSanitizer, leak detection enabled | Passed; no diagnostics reported |
| Task test with AddressSanitizer and UndefinedBehaviorSanitizer, leak detection enabled | Passed; no diagnostics reported |

This record reflects the test output supplied for the M1 review. It does not imply coverage of the recommended additions listed in Section 4.

## 7. Manual verification checklist

- [x] Parser test compiles with `-Wall -Wextra -Wpedantic -Werror`.
- [x] Parser test passes.
- [x] Task test compiles with warnings treated as errors.
- [x] Task test passes.
- [x] Parser sanitizer test completes without reported diagnostics.
- [x] Task sanitizer test completes without reported diagnostics.
- [x] Additional parser edge cases are identified and explicitly deferred as non-blocking coverage improvements.
- [x] `git diff --check` passed for the documentation update in this repository package.
- [x] Documentation describes the implemented parser and task ownership behaviour.

The unchecked items are outstanding review or coverage tasks, not failures in the verification runs recorded above.
