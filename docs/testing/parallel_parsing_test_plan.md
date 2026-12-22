# M8.5.7 Parallel Parsing Test Plan

## Increment 1 — Raw task and reader primitives

- [x] Raw task creation copies the input into independently owned storage.
- [x] Raw tasks begin with a zeroed record and `parsed == false`.
- [x] Valid raw tasks parse successfully and expose fields backed by the owned
      buffer.
- [x] Re-parsing an already parsed task is harmless.
- [x] Malformed raw task parsing returns `LOG_TASK_INVALID_RECORD` without
      transferring or destroying caller ownership.
- [x] Existing parsed-task creation retains its existing behaviour and
      allocation count.
- [x] Raw reader strips LF and CRLF line endings.
- [x] Raw reader returns syntactically malformed lines for deferred parsing.
- [x] Raw reader rejects embedded NUL bytes.
- [x] Raw reader counts every consumed line and reports EOF correctly.
- [x] Existing parsed reader, processor, worker-pool, and queue tests continue
      to pass.
- [x] AddressSanitizer and UndefinedBehaviorSanitizer suite passes.
- [x] ThreadSanitizer suite passes for existing concurrent components.

## Increment 2 — Worker-side parsing

- [x] Add `log_processor_run_parallel_batched_parsing()` without changing
      existing APIs.
- [x] Parse each raw task on exactly one worker.
- [x] Skip callbacks and statistics for malformed records.
- [x] Count invalid syntax safely across workers and embedded-NUL lines once.
- [x] Preserve valid-record accepted and completed-callback counters.
- [x] Exercise partial final batches and empty input.
- [x] Compare severity and service statistics with sequential processing.
- [x] Compare high-cardinality service statistics with 4,096 distinct services.
- [ ] Run normal, ASan/UBSan, and TSan suites on the user's local machine.

## Increment 3 — Performance evaluation (planned)

- [ ] Add a benchmark mode for worker-side parsing.
- [ ] Compare sequential, existing batched parsing-on-producer, and
      batched parsing-on-worker modes on identical datasets.
- [ ] Report medians, throughput, speedup, and variability.
- [ ] Do not claim a speedup unless measurements support it.
