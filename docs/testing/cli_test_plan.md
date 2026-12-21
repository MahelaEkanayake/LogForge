# CLI Integration Test Plan

## 1. Purpose

This plan verifies the M5.5 application command-line interface, including
argument parsing, configuration validation, sequential and parallel dispatch,
result reporting, and processing-error reporting.

## 2. Test implementation

The integration tests are implemented in `tests/test_cli.sh`. They execute the
built application as a separate process and inspect its exit status, standard
output, and standard error. Run them with:

```bash
make test-cli
```

The full `make test` target also runs the CLI integration tests after the C
component and processor tests.

## 3. Coverage

- Help output and required-input validation.
- Unknown options and invalid processing modes.
- Positive integer validation for worker count and queue capacity, including
  zero and numeric overflow.
- Rejection of worker/queue options in sequential mode.
- Duplicate input-option rejection.
- Sequential mode as the default, including paths containing spaces.
- Explicit sequential mode through short options.
- Parallel dispatch with a small configured queue and reporting of the
  selected queue capacity.
- Correct record output and summary counts for valid and malformed lines.
- Distinct service count and per-service record/severity summaries in both
  sequential and parallel modes.
- Missing input file reporting with a processing-failure exit status.

The CLI fixture contains two valid records and one malformed line. Both
processing modes must report three lines read, two accepted records, two
completed callbacks, one invalid record, two distinct services, and the
per-service totals for `auth` and `database`.

## 4. Expected exit statuses

| Scenario | Expected status |
|---|---:|
| Help | `0` |
| Successful sequential or parallel processing | `0` |
| Invalid or incomplete CLI arguments | `2` |
| Input file cannot be opened | `1` |

## 5. Commands

Run from the repository root:

```bash
make clean
make
make test-cli
make test
make test-sanitize
make test-tsan
```
