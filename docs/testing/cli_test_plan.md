# CLI Integration Test Plan

## 1. Purpose

This plan verifies the LogForge application command-line interface, including
argument parsing, configuration validation, sequential and parallel dispatch,
result reporting, per-service statistics, top error-prone service ranking,
and processing-error reporting.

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

### 3.1 Argument parsing and configuration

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

### 3.2 Processing and service summaries

- Correct record output and summary counts for valid and malformed lines.
- Distinct service count and per-service record/severity summaries in both
  sequential and parallel modes.
- Missing input file reporting with a processing-failure exit status.

The basic CLI fixture contains two valid records and one malformed line. Both
processing modes must report three lines read, two accepted records, two
completed callbacks, one invalid record, two distinct services, and the
per-service totals for `auth` and `database`.

### 3.3 Service error ranking

- Ranking is displayed after the per-service statistics summary.
- Services are ordered by descending ERROR count.
- Services with equal ERROR counts are ordered alphabetically by service name.
- Services with zero ERROR records are excluded.
- At most five services are displayed.
- Fewer than five eligible services produce only the available results.
- A dataset with no ERROR records displays the no-error message.
- Ranking output is verified in both sequential and parallel processing modes.

The ranking fixture contains six services with ERROR records and one service
with only an INFO record. Its expected top-five ranking is:

| Rank | Service | ERROR count |
|---:|---|---:|
| 1 | payment-api | 5 |
| 2 | alpha-api | 3 |
| 3 | zeta-api | 3 |
| 4 | catalog-api | 2 |
| 5 | extra-api | 1 |

The `extra-api` and `jobs-api` services both have one ERROR record. The
expected result verifies alphabetical tie-breaking at the five-result limit.
The `healthy-api` service has no ERROR records and must not appear.

A separate fixture containing INFO and WARNING records but no ERROR records
verifies the empty-ranking message.

### 3.4 Ranking API failure handling

The ranking API unit tests in `tests/test_log_service_table.c` verify
invalid arguments, inconsistent table states, allocation failure, and
preservation of caller output parameters on failure.

The CLI integration tests verify normal ranking output and the no-error case.
They do not inject allocation failures into the CLI process.

## 4. Expected exit statuses

| Scenario | Expected status |
|---|---:|
| Help | `0` |
| Successful sequential or parallel processing | `0` |
| Invalid or incomplete CLI arguments | `2` |
| Input file cannot be opened | `1` |
| Ranking generation failure | `1` |
| Standard-output failure | `1` |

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
