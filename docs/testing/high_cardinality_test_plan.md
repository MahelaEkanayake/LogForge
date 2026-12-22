# High-Cardinality Statistics Test Plan — M6.3.6

## 1. Purpose

This test validates the service-statistics implementation when a single input
contains thousands of distinct service names. It exercises repeated hash-table
growth, service lookup after growth, worker-local table aggregation, and result
ownership through the public sequential, original single-task parallel, and batch-enabled
parallel processor APIs.

The test is a correctness and stress regression. It does not establish a
throughput target or compare performance across implementations; systematic
benchmarking remains part of M8.

## 2. Test implementation

The test is implemented in `tests/test_high_cardinality.c` and is available
through these Makefile targets:

| Target | Purpose |
|---|---|
| `make test-cardinality` | Run the normal high-cardinality processor test. |
| `make test` | Run the high-cardinality test as part of the complete suite. |
| `make test-sanitize` | Run the test with AddressSanitizer and UndefinedBehaviorSanitizer. |
| `make test-tsan` | Run the test with ThreadSanitizer. |

The fixture is generated in a temporary file at test runtime and removed after
all three processing runs complete.

## 3. Input profile

The deterministic input contains:

- 4,096 distinct service names (`service_00000` through `service_04095`),
  each appearing once;
- 128 additional records attributed to the shared service `shared-api`;
- 4,224 valid records in total;
- an even distribution across DEBUG, INFO, WARNING, and ERROR.

Both parallel runs use four workers and a bounded queue capacity of 17. The
batch-enabled run uses a batch size of eight. This exercises aggregation of
worker-local tables while maintaining a queue capacity smaller than the total
input size.

## 4. Assertions

Sequential, single-task parallel, and batch-enabled parallel runs verify:

- all 4,224 lines are read, accepted, and processed;
- no records are classified as malformed;
- aggregate severity totals match the generated input;
- the result contains exactly 4,097 distinct services;
- the final table remains at or below its documented 75% load-factor threshold;
- every distinct service can be found after all required table growth;
- each generated service has exactly one record at its expected severity;
- `shared-api` has 128 records, with 32 records at each severity;
- the callback count matches the processor's completed-record count;
- the result-owned service table is destroyed after validation.

The test also checks that both parallel aggregate summaries match the
sequential aggregate totals.

## 5. Commands

Run from the repository root:

```bash
make clean
make test-cardinality
make test
make test-sanitize
make test-tsan
```

## 6. Scope and interpretation

Passing this test demonstrates correctness for the selected high-cardinality
input profile, including repeated resizing, lookup of retained entries, the
75% table load-factor invariant, and aggregation of service statistics across
both single-task and batch-enabled parallel worker models. It does
not prove correctness for every possible input size or eliminate the need for
separate allocation-failure tests. It also does not make a performance claim;
wall-clock thresholds are intentionally excluded to keep the test deterministic
across development machines.
