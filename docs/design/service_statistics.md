# Per-Service Statistics Design — M6.3

## 1. Purpose

Per-service statistics extend the M6.2 severity counters with a breakdown for
each distinct service name in the input. The design must support a service count that is not known before processing
starts, avoid a shared lock on the record-processing path, and make service-name
ownership explicit.

This document defines the M6.3 service-statistics data model, invariants,
lifecycle, processor integration, and aggregation. M6.3.1 defines the data
model; M6.3.2 implements hashing and lookup; M6.3.3 implements recording, lazy
allocation, growth, destruction, and allocation-failure handling; M6.3.4
integrates worker-owned tables into sequential and parallel processing and
merges them into caller-owned results.

## 2. Data model

### 2.1 Service statistics entry

`log_service_stats_t` represents one service and contains:

- `service_name`: heap-owned, NUL-terminated service name;
- `hash_value`: cached hash of the service name;
- `records_processed`: number of valid records attributed to the service;
- `severity_counts`: number of records at each `log_level_t` severity.

Service identity is exact and case-sensitive. For example, `api` and `API`
are distinct services. The parser rejects an empty service field; table APIs
will also reject NULL and empty names.

### 2.2 Worker-local service table

`log_service_table_t` stores entries in an open-addressed hash table using
linear probing. Each slot is either empty or occupied:

- Empty: `service_name == NULL`.
- Occupied: `service_name != NULL` and the slot owns that string allocation.

The table tracks:

- `entries`: allocated slot array;
- `capacity`: number of slots in the array;
- `count`: number of occupied slots (distinct services).

The zero-initialized state (`NULL`, zero, zero) is a valid empty table.
Storage is allocated lazily on the first insertion. The initial capacity is
16 slots; capacity doubles when another distinct insertion would exceed a
75% load factor. Capacities therefore remain powers of two. These constants
are private to `src/log_stats.c`.

### 2.3 Worker statistics integration

`log_worker_stats_t` embeds one `log_service_table_t`. Sequential processing
owns one such structure on its stack; parallel processing allocates one per
worker. Each worker is the sole writer to its own table.

## 3. Hash-table invariants

1. A zero-initialized table is valid and owns no allocation.
2. If `capacity == 0`, then `entries == NULL` and `count == 0`.
3. If `capacity > 0`, then `entries != NULL` and `capacity` is a power of two.
4. `count` equals the number of occupied slots and never exceeds capacity.
5. Every occupied slot owns exactly one non-empty service-name string.
6. No two occupied slots contain equal service names.
7. Each cached `hash_value` corresponds to its `service_name`.
8. Lookup uses the cached hash as a fast filter, then `strcmp()` to confirm
   equality.
9. Collision resolution uses linear probing and wraps at the end of the
   array.
10. The initial M6.3 table has no deletion operation; therefore it has no
    tombstones and lookup may stop at the first empty slot.
11. Resizing transfers existing string pointers into the new slot array; it
    does not duplicate or prematurely free service-name allocations.
12. A table is mutated by only one worker at a time. No internal mutex is
    required or provided.

## 4. Memory ownership and lifecycle

The table owns both its slot array and every occupied slot's service-name
string. The caller owns the `log_service_table_t` object itself (normally as a
member of a worker statistics context).

`log_service_table_record()` copies the caller's service name into
table-owned memory. An existing service is updated in place, with both the
total and severity counters checked for overflow before either is changed.
A new service is inserted after the table has enough capacity. Failed
allocation or growth leaves the original table unchanged.

`log_service_table_destroy()` frees every occupied service name, then the
slot array, and finally resets the table to the zero-initialized state. It is
safe for an already-empty table and for a table that has already been reset.

The table must not be shallow-copied after it owns allocations. A resize moves
slot ownership; it must not leave two tables believing they own the same
service-name pointers. Worker tables may be read or merged only after their
workers have terminated.

## 5. Concurrency model

Each parallel worker owns a distinct service table and may update only its
own table. The processor reads and merges those tables only after the worker
pool has shut down and joined all workers. This avoids shared locks on the
record-processing path. Sequential processing uses one table owned by the
calling thread.

## 6. Implementation stages and status

- M6.3.1: define service-entry and hash-table data structures and invariants. **Completed.**
- M6.3.2: implement the hash function and lookup/probe logic. **Completed.**
- M6.3.3: implement service recording, lazy allocation, growth, and
  destruction. Focused tests cover insertion, updates, severity accounting,
  resizing, pointer ownership transfer, destruction, and allocation failures. **Completed.**
- M6.3.4: attach one table to each worker's statistics, record service totals,
  merge worker tables after shutdown, and expose result-owned service statistics. **Completed.**
- M6.3.5: add processor and CLI regression coverage for per-service results,
  partial results, result destruction, aggregation failures, and
  sequential/parallel equivalence. **Completed.**
- M6.3.6: validate repeated table growth, retained-entry lookup, sequential
  processing, parallel worker-table aggregation, and result destruction with
  a deterministic high-cardinality input. **Completed.**

## 7. Processor integration and result ownership

`log_worker_stats_record()` updates service and severity counters as one logical
operation. It checks worker severity overflow before recording the service;
`log_service_table_record()` is failure-atomic, so severity counters are
committed only after the service update succeeds.

Sequential processing transfers its stack-owned worker service table into
`log_processor_result_t` after processing, including on partial-error returns.
Parallel processing waits for all workers to terminate, merges their tables
into `result.service_stats`, and then destroys every worker-local table. The
merge proceeds worker-by-worker and retains a valid partial result if an
allocation or overflow failure interrupts aggregation.

The result owns its service table. Callers must zero-initialize results before
first use, destroy any prior result before reuse, and call
`log_processor_result_destroy()` after inspection, including when processing
returns an error. The CLI follows this lifecycle on success and error paths.


## 8. High-cardinality validation

The M6.3.6 regression in `tests/test_high_cardinality.c` generates 4,096
distinct service names and 128 additional records for one shared service. It
processes the 4,224-record fixture sequentially and with four workers, then
checks aggregate severity totals, all 4,097 service entries, each service's
severity distribution, the documented 75% maximum load factor, and result
destruction. The parallel run uses a bounded
queue of 17 tasks. The test runs in the normal, AddressSanitizer/
UndefinedBehaviorSanitizer, and ThreadSanitizer suites.

This is a deterministic correctness/stress test, not a benchmark. It uses no
wall-clock pass/fail threshold. Systematic throughput, latency, and scalability
measurements remain in the M8 benchmarking scope. See the [M6.3.6 test plan](../testing/high_cardinality_test_plan.md).


## 8. Follow-on ranking feature

M6.4 builds on the result-owned service table defined here. The separate
[service error ranking design](service_ranking.md) specifies how ERROR-bearing
services are ranked after processing without mutating this table or adding work
to the worker record-processing path.
