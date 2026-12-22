CC = gcc

CPPFLAGS += -Iinclude

CFLAGS += -std=c11 -O2 -g \
          -Wall -Wextra -Wpedantic \
          -Wshadow -Wstrict-prototypes

THREAD_FLAGS = -pthread

SOURCES = $(wildcard src/*.c)
HEADERS = $(wildcard include/*.h)
OBJECTS = $(patsubst src/%.c,build/%.o,$(SOURCES))

TARGET = build/logforge
SANITIZED_TARGET = build/logforge_san
TSAN_TARGET = build/logforge_tsan
TEST_DIR = build/tests
BENCHMARK_TARGET = build/benchmark_processor
BENCHMARK_INPUT ?= benchmarks/data/logforge_1m_256.log
BENCHMARK_RECORDS ?= 1000000
BENCHMARK_SERVICES ?= 256
BENCHMARK_WORKERS ?= 4
BENCHMARK_QUEUE_CAPACITY ?= 64
BENCHMARK_ITERATIONS ?= 5
BENCHMARK_BATCH_RESULTS ?= benchmarks/results/m8_5_5_batch_scaling.csv
BENCHMARK_PARSING_RESULTS ?= benchmarks/results/m8_5_7_3_parsing_location.csv
PROCESSOR_SOURCES = src/log_parser.c src/log_task.c src/log_task_pool.c \
                    src/log_reader.c src/task_queue.c src/worker_pool.c \
                    src/log_stats.c src/log_processor.c

TEST_CFLAGS = $(CFLAGS) -Werror -UNDEBUG
SANITIZER_FLAGS = -O1 -fsanitize=address,undefined \
                  -fno-omit-frame-pointer
TSAN_FLAGS = -O1 -fsanitize=thread -fno-omit-frame-pointer

TEST_BINARIES = \
    $(TEST_DIR)/test_log_parser \
    $(TEST_DIR)/test_log_task \
    $(TEST_DIR)/test_log_task_pool \
    $(TEST_DIR)/test_log_reader \
    $(TEST_DIR)/test_task_queue \
    $(TEST_DIR)/test_task_queue_concurrent \
    $(TEST_DIR)/test_worker_pool \
    $(TEST_DIR)/test_worker_pool_advanced \
    $(TEST_DIR)/test_worker_pool_batch \
    $(TEST_DIR)/test_worker_pool_release \
    $(TEST_DIR)/test_log_processor \
    $(TEST_DIR)/test_log_processor_batched \
    $(TEST_DIR)/test_log_processor_parallel_parsing \
    $(TEST_DIR)/test_log_processor_task_pool \
    $(TEST_DIR)/test_log_stats \
    $(TEST_DIR)/test_log_service_table \
    $(TEST_DIR)/test_high_cardinality

SANITIZER_BINARIES = \
    $(TEST_DIR)/test_log_parser_san \
    $(TEST_DIR)/test_log_task_san \
    $(TEST_DIR)/test_log_task_pool_san \
    $(TEST_DIR)/test_log_reader_san \
    $(TEST_DIR)/test_task_queue_san \
    $(TEST_DIR)/test_task_queue_concurrent_san \
    $(TEST_DIR)/test_worker_pool_san \
    $(TEST_DIR)/test_worker_pool_advanced_san \
    $(TEST_DIR)/test_worker_pool_batch_san \
    $(TEST_DIR)/test_worker_pool_release_san \
    $(TEST_DIR)/test_log_processor_san \
    $(TEST_DIR)/test_log_processor_batched_san \
    $(TEST_DIR)/test_log_processor_parallel_parsing_san \
    $(TEST_DIR)/test_log_processor_task_pool_san \
    $(TEST_DIR)/test_log_stats_san \
    $(TEST_DIR)/test_log_service_table_san \
    $(TEST_DIR)/test_high_cardinality_san

TSAN_BINARIES = \
    $(TEST_DIR)/test_log_task_pool_tsan \
    $(TEST_DIR)/test_task_queue_concurrent_tsan \
    $(TEST_DIR)/test_worker_pool_tsan \
    $(TEST_DIR)/test_worker_pool_advanced_tsan \
    $(TEST_DIR)/test_worker_pool_batch_tsan \
    $(TEST_DIR)/test_worker_pool_release_tsan \
    $(TEST_DIR)/test_log_processor_tsan \
    $(TEST_DIR)/test_log_processor_batched_tsan \
    $(TEST_DIR)/test_log_processor_parallel_parsing_tsan \
    $(TEST_DIR)/test_log_processor_task_pool_tsan \
    $(TEST_DIR)/test_high_cardinality_tsan

.PHONY: all clean test test-cli test-stats test-cardinality test-sanitize test-tsan test-benchmark-generator benchmark benchmark-batch benchmark-parsing

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CC) $(THREAD_FLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

build/%.o: src/%.c $(HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(THREAD_FLAGS) -c $< -o $@

$(TEST_DIR):
	@mkdir -p $@

# Normal unit and integration test binaries.
$(TEST_DIR)/test_log_parser: src/log_parser.c tests/test_log_parser.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_log_task: src/log_parser.c src/log_task.c tests/test_log_task.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=malloc -o $@

$(TEST_DIR)/test_log_task_pool: src/log_parser.c src/log_task.c src/log_task_pool.c tests/test_log_task_pool.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=realloc -Wl,--wrap=pthread_cond_broadcast -o $@

$(TEST_DIR)/test_log_reader: src/log_parser.c src/log_task.c src/log_reader.c tests/test_log_reader.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=getline -o $@

$(TEST_DIR)/test_task_queue: src/log_parser.c src/log_task.c src/task_queue.c tests/test_task_queue.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_task_queue_concurrent: src/log_parser.c src/log_task.c src/task_queue.c tests/test_task_queue_concurrent.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_worker_pool: src/log_parser.c src/log_task.c src/task_queue.c src/worker_pool.c tests/test_worker_pool.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_worker_pool_advanced: src/log_parser.c src/log_task.c src/task_queue.c src/worker_pool.c tests/test_worker_pool_advanced.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=pthread_create -Wl,--wrap=pthread_cond_wait -o $@

$(TEST_DIR)/test_worker_pool_batch: src/log_parser.c src/log_task.c src/task_queue.c src/worker_pool.c tests/test_worker_pool_batch.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_worker_pool_release: src/log_parser.c src/log_task.c src/log_task_pool.c src/task_queue.c src/worker_pool.c tests/test_worker_pool_release.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_log_processor: src/log_parser.c src/log_task.c src/log_task_pool.c src/log_reader.c src/task_queue.c src/worker_pool.c src/log_stats.c src/log_processor.c tests/test_log_processor.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=pthread_create -Wl,--wrap=pthread_join -Wl,--wrap=getline -Wl,--wrap=task_queue_push -Wl,--wrap=destroy_log_task -Wl,--wrap=task_queue_pop -Wl,--wrap=malloc -Wl,--wrap=calloc -o $@

$(TEST_DIR)/test_log_processor_batched: $(PROCESSOR_SOURCES) tests/test_log_processor_batched.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_log_processor_parallel_parsing: $(PROCESSOR_SOURCES) tests/test_log_processor_parallel_parsing.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=parse_log_line -o $@

$(TEST_DIR)/test_log_processor_task_pool: $(PROCESSOR_SOURCES) tests/test_log_processor_task_pool.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=realloc -o $@

$(TEST_DIR)/test_high_cardinality: $(PROCESSOR_SOURCES) tests/test_high_cardinality.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_log_stats: src/log_stats.c tests/test_log_stats.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_log_service_table: src/log_stats.c tests/test_log_service_table.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=malloc -Wl,--wrap=calloc -o $@


# AddressSanitizer + UndefinedBehaviorSanitizer binaries.
$(TEST_DIR)/test_log_parser_san: src/log_parser.c tests/test_log_parser.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_log_task_san: src/log_parser.c src/log_task.c tests/test_log_task.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=malloc -o $@

$(TEST_DIR)/test_log_task_pool_san: src/log_parser.c src/log_task.c src/log_task_pool.c tests/test_log_task_pool.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=realloc -Wl,--wrap=pthread_cond_broadcast -o $@

$(TEST_DIR)/test_log_reader_san: src/log_parser.c src/log_task.c src/log_reader.c tests/test_log_reader.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=getline -o $@

$(TEST_DIR)/test_task_queue_san: src/log_parser.c src/log_task.c src/task_queue.c tests/test_task_queue.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_task_queue_concurrent_san: src/log_parser.c src/log_task.c src/task_queue.c tests/test_task_queue_concurrent.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_worker_pool_san: src/log_parser.c src/log_task.c src/task_queue.c src/worker_pool.c tests/test_worker_pool.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_worker_pool_advanced_san: src/log_parser.c src/log_task.c src/task_queue.c src/worker_pool.c tests/test_worker_pool_advanced.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=pthread_create -Wl,--wrap=pthread_cond_wait -o $@

$(TEST_DIR)/test_worker_pool_batch_san: src/log_parser.c src/log_task.c src/task_queue.c src/worker_pool.c tests/test_worker_pool_batch.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_worker_pool_release_san: src/log_parser.c src/log_task.c src/log_task_pool.c src/task_queue.c src/worker_pool.c tests/test_worker_pool_release.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_log_processor_san: src/log_parser.c src/log_task.c src/log_task_pool.c src/log_reader.c src/task_queue.c src/worker_pool.c src/log_stats.c src/log_processor.c tests/test_log_processor.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=pthread_create -Wl,--wrap=pthread_join -Wl,--wrap=getline -Wl,--wrap=task_queue_push -Wl,--wrap=destroy_log_task -Wl,--wrap=task_queue_pop -Wl,--wrap=malloc -Wl,--wrap=calloc -o $@

$(TEST_DIR)/test_log_processor_batched_san: $(PROCESSOR_SOURCES) tests/test_log_processor_batched.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_log_processor_parallel_parsing_san: $(PROCESSOR_SOURCES) tests/test_log_processor_parallel_parsing.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=parse_log_line -o $@

$(TEST_DIR)/test_log_processor_task_pool_san: $(PROCESSOR_SOURCES) tests/test_log_processor_task_pool.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=realloc -o $@

$(TEST_DIR)/test_high_cardinality_san: $(PROCESSOR_SOURCES) tests/test_high_cardinality.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_log_stats_san: src/log_stats.c tests/test_log_stats.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_log_service_table_san: src/log_stats.c tests/test_log_service_table.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=malloc -Wl,--wrap=calloc -o $@

# ThreadSanitizer binaries (kept separate from ASan/UBSan).
$(TEST_DIR)/test_log_task_pool_tsan: src/log_parser.c src/log_task.c src/log_task_pool.c tests/test_log_task_pool.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(TSAN_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=realloc -Wl,--wrap=pthread_cond_broadcast -o $@

$(TEST_DIR)/test_task_queue_concurrent_tsan: src/log_parser.c src/log_task.c src/task_queue.c tests/test_task_queue_concurrent.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(TSAN_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_worker_pool_tsan: src/log_parser.c src/log_task.c src/task_queue.c src/worker_pool.c tests/test_worker_pool.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(TSAN_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_worker_pool_advanced_tsan: src/log_parser.c src/log_task.c src/task_queue.c src/worker_pool.c tests/test_worker_pool_advanced.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(TSAN_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=pthread_create -Wl,--wrap=pthread_cond_wait -o $@

$(TEST_DIR)/test_worker_pool_batch_tsan: src/log_parser.c src/log_task.c src/task_queue.c src/worker_pool.c tests/test_worker_pool_batch.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(TSAN_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_worker_pool_release_tsan: src/log_parser.c src/log_task.c src/log_task_pool.c src/task_queue.c src/worker_pool.c tests/test_worker_pool_release.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(TSAN_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_log_processor_tsan: src/log_parser.c src/log_task.c src/log_task_pool.c src/log_reader.c src/task_queue.c src/worker_pool.c src/log_stats.c src/log_processor.c tests/test_log_processor.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(TSAN_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=pthread_create -Wl,--wrap=pthread_join -Wl,--wrap=getline -Wl,--wrap=task_queue_push -Wl,--wrap=destroy_log_task -Wl,--wrap=task_queue_pop -Wl,--wrap=malloc -Wl,--wrap=calloc -o $@

$(TEST_DIR)/test_log_processor_batched_tsan: $(PROCESSOR_SOURCES) tests/test_log_processor_batched.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(TSAN_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_log_processor_parallel_parsing_tsan: $(PROCESSOR_SOURCES) tests/test_log_processor_parallel_parsing.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(TSAN_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=parse_log_line -o $@

$(TEST_DIR)/test_log_processor_task_pool_tsan: $(PROCESSOR_SOURCES) tests/test_log_processor_task_pool.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(TSAN_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -Wl,--wrap=realloc -o $@

$(TEST_DIR)/test_high_cardinality_tsan: $(PROCESSOR_SOURCES) tests/test_high_cardinality.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(TSAN_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

test: $(TARGET) $(TEST_BINARIES) test-benchmark-generator
	@echo "========== PARSER TESTS =========="
	@./$(TEST_DIR)/test_log_parser
	@echo
	@echo "========== TASK TESTS =========="
	@./$(TEST_DIR)/test_log_task
	@echo
	@echo "========== REUSABLE TASK POOL TESTS =========="
	@./$(TEST_DIR)/test_log_task_pool
	@echo
	@echo "========== READER TESTS =========="
	@./$(TEST_DIR)/test_log_reader
	@echo
	@echo "========== BLOCKING TASK QUEUE TESTS =========="
	@./$(TEST_DIR)/test_task_queue
	@echo
	@echo "========== BLOCKING CONCURRENT QUEUE TESTS =========="
	@./$(TEST_DIR)/test_task_queue_concurrent
	@echo
	@echo "========== WORKER POOL TESTS =========="
	@./$(TEST_DIR)/test_worker_pool
	@echo
	@echo "========== ADVANCED WORKER POOL TESTS =========="
	@./$(TEST_DIR)/test_worker_pool_advanced
	@echo
	@echo "========== BATCH WORKER POOL TESTS =========="
	@./$(TEST_DIR)/test_worker_pool_batch
	@echo
	@echo "========== WORKER POOL CUSTOM-RELEASE TESTS =========="
	@./$(TEST_DIR)/test_worker_pool_release
	@echo
	@echo "========== LOG PROCESSOR TESTS =========="
	@./$(TEST_DIR)/test_log_processor
	@echo
	@echo "========== BATCHED LOG PROCESSOR TESTS =========="
	@./$(TEST_DIR)/test_log_processor_batched
	@echo
	@echo "========== WORKER-SIDE PARSING TESTS =========="
	@./$(TEST_DIR)/test_log_processor_parallel_parsing
	@echo
	@echo "========== REUSABLE TASK-POOL PROCESSOR TESTS =========="
	@./$(TEST_DIR)/test_log_processor_task_pool
	@echo
	@echo "========== LOG STATISTICS TESTS =========="
	@./$(TEST_DIR)/test_log_stats
	@echo
	@echo "========== CLI INTEGRATION TESTS =========="
	@sh tests/test_cli.sh ./$(TARGET)
	@echo
	@echo "========== SERVICE TABLE TESTS =========="
	@./$(TEST_DIR)/test_log_service_table
	@echo
	@echo "========== HIGH-CARDINALITY PROCESSOR TESTS =========="
	@./$(TEST_DIR)/test_high_cardinality
	@echo
	@echo "All LogForge tests passed."

# Run only the application command-line integration tests.
test-cli: $(TARGET)
	@sh tests/test_cli.sh ./$(TARGET)

# Run log statistics and service-table unit tests.
test-stats: $(TEST_DIR)/test_log_stats $(TEST_DIR)/test_log_service_table
	@echo "========== LOG STATISTICS TESTS =========="
	@./$(TEST_DIR)/test_log_stats
	@echo
	@echo "========== SERVICE TABLE TESTS =========="
	@./$(TEST_DIR)/test_log_service_table

# Run the sequential/parallel high-cardinality processor regression.
test-cardinality: $(TEST_DIR)/test_high_cardinality
	@./$(TEST_DIR)/test_high_cardinality

$(SANITIZED_TARGET): $(SOURCES) $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) -o $@ $(SOURCES)

$(TSAN_TARGET): $(SOURCES) $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(TSAN_FLAGS) $(THREAD_FLAGS) -o $@ $(SOURCES)

test-sanitize: $(SANITIZER_BINARIES) $(SANITIZED_TARGET)
	@echo "========== PARSER SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./$(TEST_DIR)/test_log_parser_san
	@echo
	@echo "========== TASK SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./$(TEST_DIR)/test_log_task_san
	@echo
	@echo "========== REUSABLE TASK POOL SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./$(TEST_DIR)/test_log_task_pool_san
	@echo
	@echo "========== READER SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./$(TEST_DIR)/test_log_reader_san
	@echo
	@echo "========== TASK QUEUE SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./$(TEST_DIR)/test_task_queue_san
	@echo
	@echo "========== CONCURRENT QUEUE SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./$(TEST_DIR)/test_task_queue_concurrent_san
	@echo
	@echo "========== WORKER POOL SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./$(TEST_DIR)/test_worker_pool_san
	@echo
	@echo "========== ADVANCED WORKER POOL SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./$(TEST_DIR)/test_worker_pool_advanced_san
	@echo
	@echo "========== BATCH WORKER POOL SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./$(TEST_DIR)/test_worker_pool_batch_san
	@echo
	@echo "========== WORKER POOL CUSTOM-RELEASE SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./$(TEST_DIR)/test_worker_pool_release_san
	@echo
	@echo "========== LOG PROCESSOR SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./$(TEST_DIR)/test_log_processor_san
	@echo
	@echo "========== BATCHED LOG PROCESSOR SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./$(TEST_DIR)/test_log_processor_batched_san
	@echo
	@echo "========== WORKER-SIDE PARSING SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./$(TEST_DIR)/test_log_processor_parallel_parsing_san
	@echo
	@echo "========== REUSABLE TASK-POOL PROCESSOR SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./$(TEST_DIR)/test_log_processor_task_pool_san
	@echo
	@echo "========== LOG STATISTICS SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./$(TEST_DIR)/test_log_stats_san
	@echo
	@echo "========== CLI ADDRESS/UNDEFINED SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 sh tests/test_cli.sh ./$(SANITIZED_TARGET)
	@echo
	@echo "========== SERVICE TABLE SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./$(TEST_DIR)/test_log_service_table_san
	@echo
	@echo "========== HIGH-CARDINALITY PROCESSOR SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./$(TEST_DIR)/test_high_cardinality_san
	@echo
	@echo "All sanitizer tests passed."

test-tsan: $(TSAN_BINARIES) $(TSAN_TARGET)
	@echo "========== THREADSANITIZER REUSABLE TASK POOL TEST =========="
	@TSAN_OPTIONS=halt_on_error=1 ./$(TEST_DIR)/test_log_task_pool_tsan
	@echo
	@echo "========== THREADSANITIZER CONCURRENT QUEUE TEST =========="
	@TSAN_OPTIONS=halt_on_error=1 ./$(TEST_DIR)/test_task_queue_concurrent_tsan
	@echo
	@echo "========== THREADSANITIZER WORKER POOL TEST =========="
	@TSAN_OPTIONS=halt_on_error=1 ./$(TEST_DIR)/test_worker_pool_tsan
	@echo
	@echo "========== ADVANCED WORKER POOL THREADSANITIZER TESTS =========="
	@TSAN_OPTIONS=halt_on_error=1 ./$(TEST_DIR)/test_worker_pool_advanced_tsan
	@echo
	@echo "========== BATCH WORKER POOL THREADSANITIZER TESTS =========="
	@TSAN_OPTIONS=halt_on_error=1 ./$(TEST_DIR)/test_worker_pool_batch_tsan
	@echo
	@echo "========== WORKER POOL CUSTOM-RELEASE THREADSANITIZER TESTS =========="
	@TSAN_OPTIONS=halt_on_error=1 ./$(TEST_DIR)/test_worker_pool_release_tsan
	@echo
	@echo "========== THREADSANITIZER LOG PROCESSOR TEST =========="
	@TSAN_OPTIONS=halt_on_error=1 ./$(TEST_DIR)/test_log_processor_tsan
	@echo
	@echo "========== BATCHED LOG PROCESSOR THREADSANITIZER TESTS =========="
	@TSAN_OPTIONS=halt_on_error=1 ./$(TEST_DIR)/test_log_processor_batched_tsan
	@echo
	@echo "========== WORKER-SIDE PARSING THREADSANITIZER TESTS =========="
	@TSAN_OPTIONS=halt_on_error=1 ./$(TEST_DIR)/test_log_processor_parallel_parsing_tsan
	@echo
	@echo "========== REUSABLE TASK-POOL PROCESSOR THREADSANITIZER TESTS =========="
	@TSAN_OPTIONS=halt_on_error=1 ./$(TEST_DIR)/test_log_processor_task_pool_tsan
	@echo
	@echo "========== HIGH-CARDINALITY PROCESSOR THREADSANITIZER TESTS =========="
	@TSAN_OPTIONS=halt_on_error=1 ./$(TEST_DIR)/test_high_cardinality_tsan
	@echo
	@echo "========== CLI THREADSANITIZER TESTS =========="
	@TSAN_OPTIONS=halt_on_error=1 sh tests/test_cli.sh ./$(TSAN_TARGET)
	@echo
	@echo "All ThreadSanitizer tests passed."

clean:
	rm -rf build

# Python unit tests for deterministic benchmark dataset generation.
test-benchmark-generator:
	@echo "========== BENCHMARK DATASET GENERATOR TESTS =========="
	python3 -m unittest discover -s tests -p 'test_generate_dataset.py' -v


# Build the direct processor API benchmark harness.
$(BENCHMARK_TARGET): $(PROCESSOR_SOURCES) benchmarks/benchmark_processor.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

benchmark: $(BENCHMARK_TARGET)

# Run the fixed M8.5.5 matrix: sequential, legacy parallel, and five batch sizes.
benchmark-batch: $(BENCHMARK_TARGET)
	./benchmarks/run_batch_experiments.sh ./$(BENCHMARK_TARGET) \
		"$(BENCHMARK_INPUT)" "$(BENCHMARK_RECORDS)" \
		"$(BENCHMARK_SERVICES)" "$(BENCHMARK_WORKERS)" \
		"$(BENCHMARK_QUEUE_CAPACITY)" "$(BENCHMARK_ITERATIONS)" \
		"$(BENCHMARK_BATCH_RESULTS)"

# Compare producer-side and worker-side parsing with the same batch size.
benchmark-parsing: $(BENCHMARK_TARGET)
	./benchmarks/run_parallel_parsing_experiments.sh ./$(BENCHMARK_TARGET) \
		"$(BENCHMARK_INPUT)" "$(BENCHMARK_RECORDS)" \
		"$(BENCHMARK_SERVICES)" "$(BENCHMARK_WORKERS)" \
		"$(BENCHMARK_QUEUE_CAPACITY)" "$(BENCHMARK_ITERATIONS)" \
		"$(BENCHMARK_PARSING_RESULTS)"
