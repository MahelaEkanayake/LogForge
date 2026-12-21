# Service Error Ranking Test Plan — M6.4

## 1. Purpose

This plan verifies the `log_service_table_rank_errors()` API, including sorting
semantics, result limits, table validation, output ownership, and allocation
failure behaviour.

## 2. Test implementation

The API tests are implemented in `tests/test_log_service_table.c` and run as
part of the service-table test executable. Run the focused tests with:

```bash
make build/tests/test_log_service_table
./build/tests/test_log_service_table
```

The complete test target runs these cases through the normal build and the
AddressSanitizer/UndefinedBehaviorSanitizer build:

```bash
make test
make test-sanitize
```

## 3. Unit-test coverage

| Test | Expected behaviour |
|---|---|
| Descending error-count ranking | More ERROR records rank first. |
| Alphabetical tie-breaking | Equal counts use ascending service-name comparison. |
| Result limit | No more than the requested number of entries is returned. |
| Empty and zero-error tables | Success with `NULL` output and zero result count. |
| Zero limit | Success with `NULL` output and zero result count. |
| Invalid arguments | Return `LOG_STATS_INVALID_ARGUMENT` without changing outputs. |
| Inconsistent table state | Occupied-slot/count mismatch and empty service names are rejected. |
| Allocation failure | Return `LOG_STATS_NO_MEMORY` and preserve output parameters. |
| Original table preservation | Ranking does not change table storage, capacity, count, or service statistics. |

The allocation-failure case uses the existing GNU linker `--wrap=malloc`
mechanism in the service-table test executable. The caller frees the returned
ranking array; the borrowed service pointers are not freed individually.

## 4. CLI integration coverage

`tests/test_cli.sh` verifies the top-five ranking in sequential and parallel
modes, descending counts, alphabetical tie-breaking at the result limit,
exclusion of a zero-error service, fewer-than-five results, and the no-error
message. See the [CLI integration test plan](cli_test_plan.md).

## 5. Verification commands

Run from the repository root:

```bash
make clean
make test
make test-sanitize
make test-tsan
```
