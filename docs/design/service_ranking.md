# Service Error Ranking Design — M6.4

## 1. Purpose

M6.4 provides a read-only ranking of services by their recorded ERROR count.
The ranking is derived from the result-owned `log_service_table_t` after
sequential or parallel processing has completed. It does not change service
statistics or add synchronization to the record-processing path.

## 2. Ranking semantics

The ranking metric is `severity_counts[LOG_ERROR]`.

1. Services with zero ERROR records are excluded.
2. Higher ERROR counts rank before lower counts.
3. Equal ERROR counts are ordered by ascending `strcmp()` comparison of the
   service names.
4. The API returns at most the caller-specified `limit` entries.
5. A zero limit or a table with no ERROR-bearing services returns success with
   a `NULL` result array and a result count of zero.

The comparison is bytewise and case-sensitive, matching the service-table
identity rules. The alphabetical tie-break makes rankings reproducible for a
fixed table contents, regardless of hash-table slot order or worker merge
insertion order.

## 3. Public interface

The public result type is:

```c
typedef struct {
    const log_service_stats_t *service;
    size_t error_count;
} log_service_error_rank_t;
```

The API is:

```c
log_stats_status_t log_service_table_rank_errors(
    const log_service_table_t *table,
    size_t limit,
    log_service_error_rank_t **ranked_out,
    size_t *ranked_count_out
);
```

The function validates its arguments and the table's basic representation,
including that `table->count` matches the observed number of occupied slots.
It returns `LOG_STATS_INVALID_ARGUMENT` for invalid arguments or inconsistent
table state, `LOG_STATS_OVERFLOW` if the result-array size cannot be
represented, and `LOG_STATS_NO_MEMORY` if allocation fails. Output parameters
are changed only on success.

## 4. Algorithm and complexity

The implementation makes two bounded scans of the hash-table slot array. The
first scan validates the occupied-slot count and counts services with at least
one ERROR. It then allocates one array sized for all eligible services. The
second scan fills that array with borrowed service-entry pointers and error
count snapshots. `qsort()` orders the array by descending error count and
ascending service name for ties. The returned count is the smaller of the
eligible-service count and the requested limit.

For `C` hash-table slots and `E` eligible services, time complexity is
O(C + E log E), and additional memory is O(E). The current implementation
sorts every eligible service before truncating to `limit`; it does not yet use a
specialized top-K selection algorithm.

## 5. Ownership and concurrency

The caller owns the returned ranking array and must release it with `free()`.
Each `service` pointer inside that array is borrowed from the source table and
must not be freed separately. The source table must remain alive and unchanged
for the entire period in which the ranking entries are accessed. The table has
no internal synchronization; ranking must not run concurrently with table
mutation.

The CLI requests at most five entries, prints them after the per-service
summary, and frees the ranking array before destroying the processor result.
The general API remains limit-configurable for other callers.

## 6. Scope boundaries

M6.4 implements ERROR-count ranking and CLI presentation. JSON output remains
future work. Systematic performance measurement and comparison of alternative
ranking algorithms belong to M8 benchmarking.
