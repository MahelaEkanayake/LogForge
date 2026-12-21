#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <stdatomic.h>

#include "log_processor.h"
#include "task_queue.h"


/*
 * Allocation fault injection for processor-level error-path tests.
 * These wrappers remain inactive unless a test selects a failing call.
 */
static size_t wrapped_malloc_calls;
static size_t fail_on_wrapped_malloc_call;
static size_t wrapped_calloc_calls;
static size_t fail_on_wrapped_calloc_call;
static pthread_t allocation_fault_thread;
static atomic_int allocation_fault_thread_valid = ATOMIC_VAR_INIT(0);

static int allocation_fault_is_enabled_for_this_thread(void)
{
    return atomic_load_explicit(
               &allocation_fault_thread_valid,
               memory_order_acquire
           ) != 0 &&
           pthread_equal(pthread_self(), allocation_fault_thread);
}

static void begin_allocation_fault_test(void)
{
    allocation_fault_thread = pthread_self();
    atomic_store_explicit(
        &allocation_fault_thread_valid, 1, memory_order_release
    );
}

static void end_allocation_fault_test(void)
{
    atomic_store_explicit(
        &allocation_fault_thread_valid, 0, memory_order_release
    );
}

void *__real_malloc(size_t size);
void *__wrap_malloc(size_t size)
{
    if (allocation_fault_is_enabled_for_this_thread() &&
        fail_on_wrapped_malloc_call != 0 &&
        wrapped_malloc_calls < fail_on_wrapped_malloc_call) {
        ++wrapped_malloc_calls;

        if (wrapped_malloc_calls == fail_on_wrapped_malloc_call) {
            errno = ENOMEM;
            return NULL;
        }
    }

    return __real_malloc(size);
}

void *__real_calloc(size_t count, size_t size);
void *__wrap_calloc(size_t count, size_t size)
{
    if (allocation_fault_is_enabled_for_this_thread() &&
        fail_on_wrapped_calloc_call != 0 &&
        wrapped_calloc_calls < fail_on_wrapped_calloc_call) {
        ++wrapped_calloc_calls;

        if (wrapped_calloc_calls == fail_on_wrapped_calloc_call) {
            errno = ENOMEM;
            return NULL;
        }
    }

    return __real_calloc(count, size);
}

#define MAX_CAPTURED_RECORDS 8
#define WORKER_COUNT 4
#define MESSAGE_SIZE 128


/* State used to test recovery from a temporary pthread_join failure. */
typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    int callback_started;
    int release_callback;
    int join_failure_injected;
    size_t callback_count;
} join_retry_context_t;

typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t condition;

    size_t successful_pushes;
    size_t callback_count;
} worker_error_context_t;

typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    int worker_error_observed;
} error_precedence_context_t;

static worker_error_context_t *active_worker_error_context;
static error_precedence_context_t *active_error_precedence_context;

static atomic_size_t wrapped_task_queue_pop_calls =
    ATOMIC_VAR_INIT(0);
static size_t fail_on_task_queue_pop_call;

static atomic_size_t observed_destroy_calls =
    ATOMIC_VAR_INIT(0);

static join_retry_context_t *active_join_retry_context;
static int fail_next_join;
static size_t wrapped_join_calls;

int __real_pthread_join(pthread_t thread, void **return_value);

/* Inject one join failure without changing the worker's joinable state. */
int __wrap_pthread_join(pthread_t thread, void **return_value)
{
    wrapped_join_calls++;

    if (fail_next_join) {
        fail_next_join = 0;

        join_retry_context_t *context = active_join_retry_context;
        assert(context != NULL);
        assert(pthread_mutex_lock(&context->mutex) == 0);

        context->join_failure_injected = 1;
        assert(pthread_cond_broadcast(&context->condition) == 0);
        assert(pthread_mutex_unlock(&context->mutex) == 0);

        return EINVAL;
    }

    return __real_pthread_join(thread, return_value);
}

/*
 * Inject a getline failure at a selected call.
 *
 * This simulates a non-EOF, non-allocation read failure.
 * The reader should classify it as LOG_READER_IO_ERROR.
 */
static size_t wrapped_getline_calls;
static size_t fail_on_wrapped_getline_call;

ssize_t __real_getline(
    char **lineptr,
    size_t *capacity,
    FILE *stream
);

ssize_t __wrap_getline(
    char **lineptr,
    size_t *capacity,
    FILE *stream
)
{
    ++wrapped_getline_calls;

    if (fail_on_wrapped_getline_call != 0 &&
        wrapped_getline_calls == fail_on_wrapped_getline_call) {

        /*
         * The error-precedence regression waits until the worker has
         * reported its independent queue failure. This makes the two
         * simultaneous error conditions deterministic.
         */
        if (active_error_precedence_context != NULL) {
            error_precedence_context_t *context =
                active_error_precedence_context;

            assert(pthread_mutex_lock(&context->mutex) == 0);

            while (!context->worker_error_observed) {
                assert(
                    pthread_cond_wait(
                        &context->condition,
                        &context->mutex
                    ) == 0
                );
            }

            assert(pthread_mutex_unlock(&context->mutex) == 0);
        }

        errno = EIO;
        return -1;
    }

    return __real_getline(lineptr, capacity, stream);
}

/*
 * Task submission failure injection.
 */
static size_t wrapped_task_queue_push_calls;
static size_t fail_on_task_queue_push_call;

static _Atomic(log_task_t *) failed_submission_task = NULL;

static atomic_size_t failed_submission_destroy_calls =
    ATOMIC_VAR_INIT(0);


/* Real task queue insertion function. */
task_queue_status_t __real_task_queue_push(
    task_queue_t *queue,
    log_task_t *task
);


/* Inject one task submission failure. */
task_queue_status_t __wrap_task_queue_push(
    task_queue_t *queue,
    log_task_t *task
)
{
    ++wrapped_task_queue_push_calls;

    if (fail_on_task_queue_push_call != 0 &&
        wrapped_task_queue_push_calls ==
            fail_on_task_queue_push_call) {

        atomic_store_explicit(
            &failed_submission_task,
            task,
            memory_order_relaxed
        );

        return TASK_QUEUE_SYNC_ERROR;
    }

    task_queue_status_t status =
        __real_task_queue_push(queue, task);

    if (status == TASK_QUEUE_OK &&
        active_worker_error_context != NULL) {

        worker_error_context_t *context =
            active_worker_error_context;

        assert(pthread_mutex_lock(&context->mutex) == 0);

        context->successful_pushes++;

        assert(
            pthread_cond_broadcast(&context->condition) == 0
        );

        assert(pthread_mutex_unlock(&context->mutex) == 0);
    }

    return status;
}

task_queue_status_t __real_task_queue_pop(
    task_queue_t *queue,
    log_task_t **task_out
);

task_queue_status_t __wrap_task_queue_pop(
    task_queue_t *queue,
    log_task_t **task_out
)
{
    size_t call_number =
        atomic_fetch_add_explicit(
            &wrapped_task_queue_pop_calls,
            1,
            memory_order_relaxed
        ) + 1;

    if (fail_on_task_queue_pop_call != 0 &&
        call_number == fail_on_task_queue_pop_call) {

        if (active_error_precedence_context != NULL) {
            error_precedence_context_t *context =
                active_error_precedence_context;

            assert(pthread_mutex_lock(&context->mutex) == 0);
            context->worker_error_observed = 1;
            assert(pthread_cond_broadcast(&context->condition) == 0);
            assert(pthread_mutex_unlock(&context->mutex) == 0);
        }

        return TASK_QUEUE_SYNC_ERROR;
    }

    return __real_task_queue_pop(queue, task_out);
}


/*
 * Track destruction of the particular task whose submission failed.
 */
void __real_destroy_log_task(log_task_t *task);

void __wrap_destroy_log_task(log_task_t *task)
{
    log_task_t *failed_task = atomic_load_explicit(
        &failed_submission_task,
        memory_order_relaxed
    );

    if (task != NULL) {
        atomic_fetch_add_explicit(
            &observed_destroy_calls,
            1,
            memory_order_relaxed
        );
    }

    if (task != NULL && task == failed_task) {
        atomic_fetch_add_explicit(
            &failed_submission_destroy_calls,
            1,
            memory_order_relaxed
        );
    }

    __real_destroy_log_task(task);
}

static size_t wrapped_create_calls;
static size_t fail_on_wrapped_create_call;

int __real_pthread_create(
    pthread_t *thread,
    const pthread_attr_t *attributes,
    void *(*start_routine)(void *),
    void *argument
);

int __wrap_pthread_create(
    pthread_t *thread,
    const pthread_attr_t *attributes,
    void *(*start_routine)(void *),
    void *argument
)
{
    ++wrapped_create_calls;

    if (fail_on_wrapped_create_call != 0 &&
        wrapped_create_calls == fail_on_wrapped_create_call) {
        return EAGAIN;
    }

    return __real_pthread_create(
        thread,
        attributes,
        start_routine,
        argument
    );
}


typedef struct {
    size_t callback_count;
    size_t incorrect_worker_ids;

    char messages[MAX_CAPTURED_RECORDS][MESSAGE_SIZE];
    size_t worker_ids[MAX_CAPTURED_RECORDS];

    log_level_t levels[MAX_CAPTURED_RECORDS];
} capture_context_t;


typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t first_wave_condition;

    size_t expected_workers;
    size_t callbacks_entered;
    size_t active_initial_callbacks;
    size_t max_active_initial_callbacks;

    int release_initial_wave;

    size_t callback_count;
    size_t incorrect_worker_ids;
    size_t invalid_level_count;
    size_t worker_counts[WORKER_COUNT];

    size_t debug_count;
    size_t info_count;
    size_t warning_count;
    size_t error_count;
} parallel_capture_context_t;


static void assert_aggregate_severity_counts(
    const log_aggregate_stats_t *stats,
    size_t total,
    size_t debug_count,
    size_t info_count,
    size_t warning_count,
    size_t error_count
)
{
    assert(stats != NULL);
    assert(stats->records_processed == total);
    assert(stats->severity_counts[LOG_DEBUG] == debug_count);
    assert(stats->severity_counts[LOG_INFO] == info_count);
    assert(stats->severity_counts[LOG_WARNING] == warning_count);
    assert(stats->severity_counts[LOG_ERROR] == error_count);
}


static void assert_service_statistics(
    const log_service_table_t *table,
    const char *service_name,
    size_t total,
    size_t debug_count,
    size_t info_count,
    size_t warning_count,
    size_t error_count
)
{
    const log_service_stats_t *service = NULL;
    assert(log_service_table_find(table, service_name, &service) == LOG_STATS_OK);
    assert(service != NULL);
    assert(service->records_processed == total);
    assert(service->severity_counts[LOG_DEBUG] == debug_count);
    assert(service->severity_counts[LOG_INFO] == info_count);
    assert(service->severity_counts[LOG_WARNING] == warning_count);
    assert(service->severity_counts[LOG_ERROR] == error_count);
}


static void assert_service_tables_equal(
    const log_service_table_t *left,
    const log_service_table_t *right
)
{
    assert(left != NULL);
    assert(right != NULL);
    assert(left->count == right->count);

    for (size_t slot = 0; slot < left->capacity; slot++) {
        const log_service_stats_t *left_entry = &left->entries[slot];
        if (left_entry->service_name == NULL) {
            continue;
        }

        const log_service_stats_t *right_entry = NULL;
        assert(log_service_table_find(
            right, left_entry->service_name, &right_entry
        ) == LOG_STATS_OK);
        assert(right_entry->records_processed == left_entry->records_processed);
        for (size_t level = 0; level < (size_t)LOG_LEVEL_COUNT; level++) {
            assert(right_entry->severity_counts[level] ==
                   left_entry->severity_counts[level]);
        }
    }
}


/* Create a temporary file containing the supplied data. */
static int create_temp_file(
    char *path,
    size_t path_size,
    const char *contents,
    size_t length
)
{
    const char template[] = "/tmp/logforge-processor-XXXXXX";

    if (path_size < sizeof(template)) {
        return -1;
    }

    memcpy(path, template, sizeof(template));

    int fd = mkstemp(path);

    if (fd == -1) {
        return -1;
    }

    FILE *file = fdopen(fd, "wb");

    if (file == NULL) {
        close(fd);
        unlink(path);
        return -1;
    }

    size_t written = fwrite(contents, 1, length, file);
    int close_status = fclose(file);

    if (written != length || close_status != 0) {
        unlink(path);
        return -1;
    }

    return 0;
}


/* Capture records during sequential processing. */
static void capture_record(
    const log_record_t *record,
    size_t worker_id,
    void *context
)
{
    capture_context_t *capture = context;

    assert(record != NULL);
    assert(capture != NULL);

    size_t index = capture->callback_count;

    assert(index < MAX_CAPTURED_RECORDS);

    capture->worker_ids[index] = worker_id;

    if (worker_id != 0) {
        capture->incorrect_worker_ids++;
    }

    int written = snprintf(
        capture->messages[index],
        MESSAGE_SIZE,
        "%s",
        record->message
    );

    assert(written >= 0);
    assert((size_t)written < MESSAGE_SIZE);

    capture->levels[index] = record->level;

    capture->callback_count++;
}


/*
 * Callback for parallel processing.
 *
 * The first WORKER_COUNT callbacks wait at a barrier.
 * This proves that all configured workers can execute callbacks
 * concurrently rather than processing everything sequentially.
 */
static void capture_parallel_record(
    const log_record_t *record,
    size_t worker_id,
    void *context
)
{
    parallel_capture_context_t *capture = context;

    assert(record != NULL);
    assert(capture != NULL);

    assert(pthread_mutex_lock(&capture->mutex) == 0);

    capture->callback_count++;

    if (worker_id >= capture->expected_workers) {
        capture->incorrect_worker_ids++;
    } else {
        capture->worker_counts[worker_id]++;
    }

    switch (record->level) {
        case LOG_DEBUG:
            capture->debug_count++;
            break;

        case LOG_INFO:
            capture->info_count++;
            break;

        case LOG_WARNING:
            capture->warning_count++;
            break;

        case LOG_ERROR:
            capture->error_count++;
            break;

        default:
            capture->invalid_level_count++;
            break;
    }

    /*
     * Hold the first callbacks until every worker has entered.
     */
    if (capture->callbacks_entered < capture->expected_workers) {

        capture->callbacks_entered++;
        capture->active_initial_callbacks++;

        if (capture->active_initial_callbacks >
            capture->max_active_initial_callbacks) {

            capture->max_active_initial_callbacks =
                capture->active_initial_callbacks;
        }

        if (capture->callbacks_entered ==
            capture->expected_workers) {

            capture->release_initial_wave = 1;

            assert(
                pthread_cond_broadcast(
                    &capture->first_wave_condition
                ) == 0
            );
        }

        while (!capture->release_initial_wave) {
            assert(
                pthread_cond_wait(
                    &capture->first_wave_condition,
                    &capture->mutex
                ) == 0
            );
        }

        capture->active_initial_callbacks--;
    }

    assert(pthread_mutex_unlock(&capture->mutex) == 0);
}


/* Hold one worker callback until a join failure has been injected. */
static void join_retry_callback(
    const log_record_t *record,
    size_t worker_id,
    void *opaque_context
)
{
    (void)worker_id;

    join_retry_context_t *context = opaque_context;
    assert(record != NULL);
    assert(context != NULL);
    assert(pthread_mutex_lock(&context->mutex) == 0);

    context->callback_started = 1;
    assert(pthread_cond_broadcast(&context->condition) == 0);

    while (!context->release_callback) {
        assert(
            pthread_cond_wait(&context->condition, &context->mutex) == 0
        );
    }

    context->callback_count++;
    assert(pthread_mutex_unlock(&context->mutex) == 0);
}

/* Release the callback only after the processor has seen the injected error. */
static void *release_join_retry_callback(void *opaque_context)
{
    join_retry_context_t *context = opaque_context;
    assert(pthread_mutex_lock(&context->mutex) == 0);

    while (!context->callback_started || !context->join_failure_injected) {
        assert(
            pthread_cond_wait(&context->condition, &context->mutex) == 0
        );
    }

    context->release_callback = 1;
    assert(pthread_cond_broadcast(&context->condition) == 0);
    assert(pthread_mutex_unlock(&context->mutex) == 0);

    return NULL;
}

static void worker_error_callback(
    const log_record_t *record,
    size_t worker_id,
    void *opaque_context
)
{
    (void)worker_id;

    worker_error_context_t *context = opaque_context;

    assert(record != NULL);
    assert(context != NULL);

    assert(pthread_mutex_lock(&context->mutex) == 0);

    context->callback_count++;

    /*
     * Hold the first callback until both tasks have been
     * submitted successfully.
     */
    while (context->successful_pushes < 2) {
        assert(
            pthread_cond_wait(
                &context->condition,
                &context->mutex
            ) == 0
        );
    }

    assert(pthread_mutex_unlock(&context->mutex) == 0);
}


static void test_sequential_processing(void)
{
    const char *contents =
        "2026-12-20 10:00:00|INFO|auth|User logged in\n"
        "INVALID RECORD\n"
        "2026-12-20 10:00:02|ERROR|database|Connection failed\n"
        "2026-12-20 10:00:03|WARNING|network|High latency";

    char path[] = "/tmp/logforge-processor-XXXXXX";

    assert(create_temp_file(
        path,
        sizeof(path),
        contents,
        strlen(contents)
    ) == 0);

    capture_context_t capture = {0};
    log_processor_result_t result = {0};

    log_processor_status_t status =
        log_processor_run_sequential(
            path,
            capture_record,
            &capture,
            &result
        );

    assert(status == LOG_PROCESSOR_OK);

    assert(result.lines_read == 4);
    assert(result.records_accepted == 3);
    assert(result.records_processed == 3);
    assert(result.invalid_records == 1);
    assert_aggregate_severity_counts(
        &result.aggregate_stats, 3, 0, 1, 1, 1
    );
    assert(result.service_stats.count == 3U);
    assert_service_statistics(&result.service_stats, "auth", 1, 0, 1, 0, 0);
    assert_service_statistics(&result.service_stats, "database", 1, 0, 0, 0, 1);
    assert_service_statistics(&result.service_stats, "network", 1, 0, 0, 1, 0);

    assert(capture.callback_count == 3);
    assert(capture.incorrect_worker_ids == 0);

    assert(strcmp(
        capture.messages[0],
        "User logged in"
    ) == 0);

    assert(strcmp(
        capture.messages[1],
        "Connection failed"
    ) == 0);

    assert(strcmp(
        capture.messages[2],
        "High latency"
    ) == 0);

    assert(capture.levels[0] == LOG_INFO);
    assert(capture.levels[1] == LOG_ERROR);
    assert(capture.levels[2] == LOG_WARNING);

    for (size_t i = 0; i < capture.callback_count; i++) {
        assert(capture.worker_ids[i] == 0);
    }

    unlink(path);

    printf("[PASS] Sequential processing, ordering and statistics\n");

    log_processor_result_destroy(&result);
}

static void test_sequential_reader_io_error(void)
{
    const char *contents =
        "2026-12-20 10:00:00|INFO|api|First record\n"
        "INVALID RECORD\n"
        "2026-12-20 10:00:02|ERROR|database|Never reached\n";

    char path[] = "/tmp/logforge-processor-XXXXXX";

    assert(create_temp_file(
        path,
        sizeof(path),
        contents,
        strlen(contents)
    ) == 0);

    capture_context_t capture = {0};
    log_processor_result_t result = {0};

    wrapped_getline_calls = 0;
    fail_on_wrapped_getline_call = 3;

    log_processor_status_t status =
        log_processor_run_sequential(
            path,
            capture_record,
            &capture,
            &result
        );

    fail_on_wrapped_getline_call = 0;

    assert(wrapped_getline_calls == 3);

    assert(status == LOG_PROCESSOR_IO_ERROR);

    assert(result.lines_read == 2);
    assert(result.records_accepted == 1);
    assert(result.records_processed == 1);
    assert(result.invalid_records == 1);
    assert_aggregate_severity_counts(
        &result.aggregate_stats, 1, 0, 1, 0, 0
    );
    assert(result.service_stats.count == 1U);
    assert_service_statistics(&result.service_stats, "api", 1, 0, 1, 0, 0);

    assert(capture.callback_count == 1);

    assert(strcmp(
        capture.messages[0],
        "First record"
    ) == 0);

    unlink(path);

    puts("[PASS] Sequential reader I/O error and partial results");

    log_processor_result_destroy(&result);
}


static void test_empty_file(void)
{
    char path[] = "/tmp/logforge-processor-XXXXXX";

    assert(create_temp_file(path, sizeof(path), "", 0) == 0);

    capture_context_t capture = {0};
    log_processor_result_t result = {0};

    log_processor_status_t status =
        log_processor_run_sequential(
            path,
            capture_record,
            &capture,
            &result
        );

    assert(status == LOG_PROCESSOR_OK);

    assert(result.lines_read == 0);
    assert(result.records_accepted == 0);
    assert(result.records_processed == 0);
    assert(result.invalid_records == 0);
    assert_aggregate_severity_counts(
        &result.aggregate_stats, 0, 0, 0, 0, 0
    );

    assert(capture.callback_count == 0);

    unlink(path);

    printf("[PASS] Empty-file processing\n");

    log_processor_result_destroy(&result);
}


static void test_missing_file(void)
{
    char path[128];

    snprintf(
        path,
        sizeof(path),
        "/tmp/logforge-missing-%ld",
        (long)getpid()
    );

    unlink(path);

    capture_context_t capture = {0};

    log_processor_result_t result = {
        .lines_read = 100,
        .records_accepted = 100,
        .records_processed = 100,
        .invalid_records = 100
    };

    log_processor_status_t status =
        log_processor_run_sequential(
            path,
            capture_record,
            &capture,
            &result
        );

    assert(status == LOG_PROCESSOR_OPEN_FAILED);

    assert(result.lines_read == 0);
    assert(result.records_accepted == 0);
    assert(result.records_processed == 0);
    assert(result.invalid_records == 0);

    assert(capture.callback_count == 0);

    printf("[PASS] Missing-file handling\n");

    log_processor_result_destroy(&result);
}


static void test_invalid_arguments(void)
{
    log_processor_result_t result = {
        .lines_read = 100,
        .records_accepted = 100,
        .records_processed = 100,
        .invalid_records = 100
    };

    assert(log_processor_run_sequential(
        NULL,
        capture_record,
        NULL,
        &result
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    assert(result.lines_read == 0);
    assert(result.records_accepted == 0);
    assert(result.records_processed == 0);
    assert(result.invalid_records == 0);

    result.lines_read = 100;

    assert(log_processor_run_sequential(
        "data/sample.log",
        NULL,
        NULL,
        &result
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    assert(result.lines_read == 0);

    assert(log_processor_run_sequential(
        "data/sample.log",
        capture_record,
        NULL,
        NULL
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    printf("[PASS] Invalid sequential processor arguments\n");

    log_processor_result_destroy(&result);
}


static void test_parallel_startup_failure(size_t fail_on_call)
{
    const char *contents =
        "2026-12-20 10:00:00|INFO|engine|Startup failure test\n";

    char path[] = "/tmp/logforge-processor-XXXXXX";

    assert(create_temp_file(
        path,
        sizeof(path),
        contents,
        strlen(contents)
    ) == 0);

    capture_context_t capture = {0};
    log_processor_result_t result = {0};

    wrapped_create_calls = 0;
    fail_on_wrapped_create_call = fail_on_call;

    log_processor_status_t status =
        log_processor_run_parallel(
            path,
            2,
            1,
            capture_record,
            &capture,
            &result
        );

    /* Disable injection before any subsequent thread operations. */
    fail_on_wrapped_create_call = 0;

    assert(wrapped_create_calls == fail_on_call);

    assert(status == LOG_PROCESSOR_WORKER_POOL_ERROR);

    /* No records should be read because startup failed first. */
    assert(result.lines_read == 0);
    assert(result.records_accepted == 0);
    assert(result.records_processed == 0);
    assert(result.invalid_records == 0);

    assert(capture.callback_count == 0);

    unlink(path);

    if (fail_on_call == 1) {
        puts("[PASS] Processor cleanup after first worker creation failure");
    } else {
        puts("[PASS] Processor cleanup after partial worker creation failure");
    }

    log_processor_result_destroy(&result);
}


/* Test concurrent processing with four workers. */
static void test_parallel_processing(void)
{
    const char *contents =
        "2026-12-20 10:00:00|INFO|auth|First record\n"
        "2026-12-20 10:00:01|ERROR|database|Second record\n"
        "2026-12-20 10:00:02|WARNING|network|Third record\n"
        "2026-12-20 10:00:03|DEBUG|engine|Fourth record\n"
        "INVALID RECORD\n"
        "2026-12-20 10:00:05|INFO|auth|Sixth record\n"
        "2026-12-20 10:00:06|ERROR|storage|Seventh record\n"
        "2026-12-20 10:00:07|WARNING|api|Eighth record\n"
        "2026-12-20 10:00:08|INFO|cache|Ninth record";

    char path[] = "/tmp/logforge-processor-XXXXXX";

    assert(create_temp_file(
        path,
        sizeof(path),
        contents,
        strlen(contents)
    ) == 0);

    parallel_capture_context_t capture = {0};

    capture.expected_workers = WORKER_COUNT;

    assert(pthread_mutex_init(&capture.mutex, NULL) == 0);

    assert(
        pthread_cond_init(
            &capture.first_wave_condition,
            NULL
        ) == 0
    );

    log_processor_result_t result = {0};

    log_processor_status_t status =
        log_processor_run_parallel(
            path,
            WORKER_COUNT,
            2,
            capture_parallel_record,
            &capture,
            &result
        );

    assert(status == LOG_PROCESSOR_OK);

    assert(result.lines_read == 9);
    assert(result.records_accepted == 8);
    assert(result.records_processed == 8);
    assert(result.invalid_records == 1);
    assert_aggregate_severity_counts(
        &result.aggregate_stats, 8, 1, 3, 2, 2
    );
    assert(result.service_stats.count == 7U);
    assert_service_statistics(&result.service_stats, "auth", 2, 0, 2, 0, 0);
    assert_service_statistics(&result.service_stats, "database", 1, 0, 0, 0, 1);
    assert_service_statistics(&result.service_stats, "network", 1, 0, 0, 1, 0);
    assert_service_statistics(&result.service_stats, "engine", 1, 1, 0, 0, 0);
    assert_service_statistics(&result.service_stats, "storage", 1, 0, 0, 0, 1);
    assert_service_statistics(&result.service_stats, "api", 1, 0, 0, 1, 0);
    assert_service_statistics(&result.service_stats, "cache", 1, 0, 1, 0, 0);

    assert(capture.callback_count == 8);
    assert(capture.incorrect_worker_ids == 0);
    assert(capture.invalid_level_count == 0);

    /* Every configured worker must execute at least one callback. */
    for (size_t i = 0; i < WORKER_COUNT; i++) {
        assert(capture.worker_counts[i] > 0);
    }

    /* All four workers must have been executing callbacks together. */
    assert(capture.max_active_initial_callbacks == WORKER_COUNT);

    assert(capture.active_initial_callbacks == 0);

    /* Verify the processed severity distribution. */
    assert(capture.info_count == 3);
    assert(capture.error_count == 2);
    assert(capture.warning_count == 2);
    assert(capture.debug_count == 1);

    assert(pthread_cond_destroy(&capture.first_wave_condition) == 0);
    assert(pthread_mutex_destroy(&capture.mutex) == 0);

    unlink(path);

    printf("[PASS] Parallel processing with four workers\n");
    printf("[PASS] Unique worker IDs and concurrent callbacks\n");
    printf("[PASS] Parallel processing statistics and queue draining\n");

    log_processor_result_destroy(&result);
}


/*
 * Verify that parallel processing retries shutdown after a one-shot
 * pthread_join failure while keeping its callback context alive.
 */
static void test_parallel_shutdown_retries_join_failure(void)
{
    const char *contents =
        "2026-12-20 10:00:00|INFO|engine|Join retry record\n";

    char path[] = "/tmp/logforge-processor-XXXXXX";
    assert(create_temp_file(
        path, sizeof(path), contents, strlen(contents)
    ) == 0);

    join_retry_context_t context = {0};
    assert(pthread_mutex_init(&context.mutex, NULL) == 0);
    assert(pthread_cond_init(&context.condition, NULL) == 0);

    active_join_retry_context = &context;
    fail_next_join = 1;
    wrapped_join_calls = 0;

    pthread_t releaser_thread;
    assert(
        pthread_create(
            &releaser_thread, NULL, release_join_retry_callback, &context
        ) == 0
    );

    log_processor_result_t result = {0};
    log_processor_status_t status = log_processor_run_parallel(
        path, 1, 1, join_retry_callback, &context, &result
    );

    assert(status == LOG_PROCESSOR_OK);
    assert(result.lines_read == 1);
    assert(result.records_accepted == 1);
    assert(result.records_processed == 1);
    assert(result.invalid_records == 0);

    assert(context.callback_started == 1);
    assert(context.join_failure_injected == 1);
    assert(context.callback_count == 1);

    /* First join is injected to fail; the retry calls the real join. */
    assert(wrapped_join_calls == 2);

    assert(pthread_join(releaser_thread, NULL) == 0);
    active_join_retry_context = NULL;

    assert(pthread_cond_destroy(&context.condition) == 0);
    assert(pthread_mutex_destroy(&context.mutex) == 0);
    assert(unlink(path) == 0);

    puts(
        "[PASS] Parallel shutdown retries after temporary pthread_join failure"
    );

    log_processor_result_destroy(&result);
}


static void test_sequential_parallel_statistics_equivalence(void)
{
    const char *contents =
        "2026-12-20 10:00:00|DEBUG|engine|Debug event\n"
        "2026-12-20 10:00:01|INFO|api|Information event\n"
        "2026-12-20 10:00:02|WARNING|network|Warning event\n"
        "2026-12-20 10:00:03|ERROR|database|Error event\n";

    char path[] = "/tmp/logforge-processor-XXXXXX";
    assert(create_temp_file(path, sizeof(path), contents, strlen(contents)) == 0);

    capture_context_t sequential_capture = {0};
    log_processor_result_t sequential_result = {0};

    log_processor_status_t sequential_status = log_processor_run_sequential(
        path,
        capture_record,
        &sequential_capture,
        &sequential_result
    );

    assert(sequential_status == LOG_PROCESSOR_OK);
    assert(sequential_result.records_processed == 4);
    assert_aggregate_severity_counts(
        &sequential_result.aggregate_stats, 4, 1, 1, 1, 1
    );

    parallel_capture_context_t parallel_capture = {0};
    parallel_capture.expected_workers = WORKER_COUNT;
    assert(pthread_mutex_init(&parallel_capture.mutex, NULL) == 0);
    assert(pthread_cond_init(
        &parallel_capture.first_wave_condition,
        NULL
    ) == 0);

    log_processor_result_t parallel_result = {0};
    log_processor_status_t parallel_status = log_processor_run_parallel(
        path,
        WORKER_COUNT,
        WORKER_COUNT,
        capture_parallel_record,
        &parallel_capture,
        &parallel_result
    );

    assert(parallel_status == LOG_PROCESSOR_OK);
    assert(parallel_result.records_processed == 4);
    assert_aggregate_severity_counts(
        &parallel_result.aggregate_stats, 4, 1, 1, 1, 1
    );

    assert(parallel_result.aggregate_stats.records_processed ==
           sequential_result.aggregate_stats.records_processed);
    assert_service_tables_equal(
        &sequential_result.service_stats,
        &parallel_result.service_stats
    );
    assert_service_statistics(
        &parallel_result.service_stats, "engine", 1, 1, 0, 0, 0
    );

    for (size_t level = 0; level < (size_t)LOG_LEVEL_COUNT; level++) {
        assert(
            parallel_result.aggregate_stats.severity_counts[level] ==
            sequential_result.aggregate_stats.severity_counts[level]
        );
    }

    assert(parallel_capture.callback_count == 4);
    assert(parallel_capture.incorrect_worker_ids == 0);
    assert(parallel_capture.invalid_level_count == 0);
    assert(parallel_capture.max_active_initial_callbacks == WORKER_COUNT);

    assert(pthread_cond_destroy(&parallel_capture.first_wave_condition) == 0);
    assert(pthread_mutex_destroy(&parallel_capture.mutex) == 0);
    assert(unlink(path) == 0);

    puts("[PASS] Sequential and parallel severity statistics are identical");

    log_processor_result_destroy(&sequential_result);
    log_processor_result_destroy(&parallel_result);
}


static void test_parallel_reader_io_error(void)
{
    const char *contents =
        "2026-12-20 10:00:00|INFO|api|First record\n"
        "INVALID RECORD\n"
        "2026-12-20 10:00:02|ERROR|database|Never reached\n";

    char path[] = "/tmp/logforge-processor-XXXXXX";

    assert(create_temp_file(
        path,
        sizeof(path),
        contents,
        strlen(contents)
    ) == 0);

    capture_context_t capture = {0};
    log_processor_result_t result = {0};

    wrapped_getline_calls = 0;
    fail_on_wrapped_getline_call = 3;

    log_processor_status_t status =
        log_processor_run_parallel(
            path,
            1,
            1,
            capture_record,
            &capture,
            &result
        );

    fail_on_wrapped_getline_call = 0;

    assert(wrapped_getline_calls == 3);

    assert(status == LOG_PROCESSOR_IO_ERROR);

    assert(result.lines_read == 2);
    assert(result.records_accepted == 1);
    assert(result.records_processed == 1);
    assert(result.invalid_records == 1);
    assert_aggregate_severity_counts(
        &result.aggregate_stats, 1, 0, 1, 0, 0
    );

    /*
     * The accepted task must finish before the processor returns.
     */
    assert(capture.callback_count == 1);

    assert(strcmp(
        capture.messages[0],
        "First record"
    ) == 0);

    unlink(path);

    puts("[PASS] Parallel reader I/O error and graceful queue draining");

    log_processor_result_destroy(&result);
}


static void test_parallel_submission_failure_ownership(void)
{
    const char *contents =
        "2026-12-20 10:00:00|INFO|api|First accepted record\n"
        "2026-12-20 10:00:01|ERROR|database|Rejected record";

    char path[] = "/tmp/logforge-processor-XXXXXX";

    assert(create_temp_file(
        path,
        sizeof(path),
        contents,
        strlen(contents)
    ) == 0);

    capture_context_t capture = {0};
    log_processor_result_t result = {0};

    /*
     * Fail the second task submission.
     * The first submission must reach the real bounded queue.
     */
    wrapped_task_queue_push_calls = 0;
    fail_on_task_queue_push_call = 2;

    atomic_store_explicit(
        &failed_submission_task,
        NULL,
        memory_order_relaxed
    );

    atomic_store_explicit(
        &failed_submission_destroy_calls,
        0,
        memory_order_relaxed
    );

    log_processor_status_t status =
        log_processor_run_parallel(
            path,
            1,
            2,
            capture_record,
            &capture,
            &result
        );

    /*
     * Disable failure injection before performing any further
     * operations involving the task queue.
     */
    fail_on_task_queue_push_call = 0;

    assert(wrapped_task_queue_push_calls == 2);

    assert(status == LOG_PROCESSOR_WORKER_POOL_ERROR);

    /*
     * The first task was accepted.
     * The second task was rejected.
     */
    assert(result.lines_read == 2);
    assert(result.records_accepted == 1);
    assert(result.records_processed == 1);
    assert(result.invalid_records == 0);

    /*
     * Only the first record should reach the callback.
     */
    assert(capture.callback_count == 1);

    assert(strcmp(
        capture.messages[0],
        "First accepted record"
    ) == 0);

    /*
     * Verify that the rejected task was destroyed exactly once.
     */
    assert(
        atomic_load_explicit(
            &failed_submission_task,
            memory_order_relaxed
        ) != NULL
    );

    assert(
        atomic_load_explicit(
            &failed_submission_destroy_calls,
            memory_order_relaxed
        ) == 1
    );

    atomic_store_explicit(
        &failed_submission_task,
        NULL,
        memory_order_relaxed
    );

    unlink(path);

    puts(
        "[PASS] Parallel submission failure preserves task ownership"
    );

    puts(
        "[PASS] Rejected task is destroyed exactly once"
    );

    puts(
        "[PASS] Previously accepted tasks drain during shutdown"
    );

    log_processor_result_destroy(&result);
}


static void test_parallel_worker_error_propagation(void)
{
    const char *contents =
        "2026-12-20 10:00:00|INFO|api|First record\n"
        "2026-12-20 10:00:01|ERROR|database|Second record";

    char path[] = "/tmp/logforge-processor-XXXXXX";

    assert(create_temp_file(
        path,
        sizeof(path),
        contents,
        strlen(contents)
    ) == 0);

    worker_error_context_t context = {0};

    assert(pthread_mutex_init(&context.mutex, NULL) == 0);

    assert(
        pthread_cond_init(&context.condition, NULL) == 0
    );

    active_worker_error_context = &context;

    wrapped_task_queue_push_calls = 0;
    fail_on_task_queue_push_call = 0;

    atomic_store_explicit(
        &wrapped_task_queue_pop_calls,
        0,
        memory_order_relaxed
    );
    fail_on_task_queue_pop_call = 2;

    atomic_store_explicit(
        &observed_destroy_calls,
        0,
        memory_order_relaxed
    );

    log_processor_result_t result = {0};

    log_processor_status_t status =
        log_processor_run_parallel(
            path,
            1,
            2,
            worker_error_callback,
            &context,
            &result
        );

    /* Disable injection after all worker threads have terminated. */
    fail_on_task_queue_pop_call = 0;
    active_worker_error_context = NULL;

    assert(wrapped_task_queue_push_calls == 2);
    assert(
        atomic_load_explicit(
            &wrapped_task_queue_pop_calls,
            memory_order_relaxed
        ) == 2
    );

    assert(status == LOG_PROCESSOR_WORKER_POOL_ERROR);

    assert(result.lines_read == 2);
    assert(result.records_accepted == 2);
    assert(result.records_processed == 1);
    assert(result.invalid_records == 0);
    assert_aggregate_severity_counts(
        &result.aggregate_stats, 1, 0, 1, 0, 0
    );

    assert(context.successful_pushes == 2);
    assert(context.callback_count == 1);

    /*
     * First task: destroyed by worker.
     * Second task: destroyed when the remaining queue is destroyed.
     */
    assert(
        atomic_load_explicit(
            &observed_destroy_calls,
            memory_order_relaxed
        ) == 2
    );

    assert(pthread_cond_destroy(&context.condition) == 0);
    assert(pthread_mutex_destroy(&context.mutex) == 0);

    unlink(path);

    puts("[PASS] Worker queue error propagates to processor");
    puts("[PASS] Partial processing results remain accurate");
    puts("[PASS] Pending tasks are destroyed after worker failure");

    log_processor_result_destroy(&result);
}


/*
 * Verify that a producer-side reader error takes precedence over a worker
 * shutdown error, while already accepted work completes and is destroyed.
 * The getline wrapper waits for the worker's injected second-pop failure so
 * both error conditions are guaranteed to occur in the same processing run.
 */
static void test_parallel_reader_error_precedes_worker_shutdown_error(void)
{
    const char *contents =
        "2026-12-20 10:00:00|INFO|api|Accepted record\n"
        "2026-12-20 10:00:01|ERROR|database|Reader failure follows\n";
    char path[] = "/tmp/logforge-processor-XXXXXX";
    assert(create_temp_file(path, sizeof(path), contents, strlen(contents)) == 0);

    capture_context_t capture = {0};
    log_processor_result_t result = {0};
    error_precedence_context_t context = {0};

    assert(pthread_mutex_init(&context.mutex, NULL) == 0);
    assert(pthread_cond_init(&context.condition, NULL) == 0);

    active_error_precedence_context = &context;

    wrapped_getline_calls = 0;
    fail_on_wrapped_getline_call = 2;

    atomic_store_explicit(
        &wrapped_task_queue_pop_calls,
        0,
        memory_order_relaxed
    );
    fail_on_task_queue_pop_call = 2;

    atomic_store_explicit(
        &observed_destroy_calls,
        0,
        memory_order_relaxed
    );

    log_processor_status_t status = log_processor_run_parallel(
        path,
        1,
        2,
        capture_record,
        &capture,
        &result
    );

    /* All workers have been joined before disabling shared test hooks. */
    fail_on_wrapped_getline_call = 0;
    fail_on_task_queue_pop_call = 0;
    active_error_precedence_context = NULL;

    assert(status == LOG_PROCESSOR_IO_ERROR);
    assert(wrapped_getline_calls == 2);
    assert(
        atomic_load_explicit(
            &wrapped_task_queue_pop_calls,
            memory_order_relaxed
        ) == 2
    );

    assert(result.lines_read == 1);
    assert(result.records_accepted == 1);
    assert(result.records_processed == 1);
    assert(result.invalid_records == 0);
    assert_aggregate_severity_counts(
        &result.aggregate_stats, 1, 0, 1, 0, 0
    );

    assert(capture.callback_count == 1);
    assert(strcmp(capture.messages[0], "Accepted record") == 0);

    assert(context.worker_error_observed == 1);
    assert(
        atomic_load_explicit(
            &observed_destroy_calls,
            memory_order_relaxed
        ) == 1
    );

    assert(pthread_cond_destroy(&context.condition) == 0);
    assert(pthread_mutex_destroy(&context.mutex) == 0);
    assert(unlink(path) == 0);

    puts(
        "[PASS] Reader I/O error takes precedence over worker shutdown error"
    );
    puts(
        "[PASS] Accepted work is completed and released during combined failure"
    );

    log_processor_result_destroy(&result);
}


/*
 * Verify that sequential processing maps reader and task allocation
 * failures to LOG_PROCESSOR_NO_MEMORY while preserving partial results.
 */
static void test_sequential_reader_structure_allocation_failure(void)
{
    const char *contents =
        "2026-12-20 10:00:00|INFO|api|Reader allocation failure\n";
    char path[] = "/tmp/logforge-processor-XXXXXX";
    assert(create_temp_file(path, sizeof(path), contents, strlen(contents)) == 0);

    capture_context_t capture = {0};
    log_processor_result_t result = {0};

    begin_allocation_fault_test();
    wrapped_calloc_calls = 0;
    fail_on_wrapped_calloc_call = 1;

    log_processor_status_t status = log_processor_run_sequential(
        path, capture_record, &capture, &result
    );

    fail_on_wrapped_calloc_call = 0;
    end_allocation_fault_test();

    assert(wrapped_calloc_calls == 1);
    assert(status == LOG_PROCESSOR_NO_MEMORY);
    assert(result.lines_read == 0);
    assert(result.records_accepted == 0);
    assert(result.records_processed == 0);
    assert(result.invalid_records == 0);
    assert(capture.callback_count == 0);

    assert(unlink(path) == 0);
    puts("[PASS] Sequential processor maps reader allocation failure");

    log_processor_result_destroy(&result);
}


static void test_sequential_task_allocation_failure(size_t fail_on_call)
{
    const char *contents =
        "2026-12-20 10:00:00|INFO|api|First record\n"
        "2026-12-20 10:00:01|ERROR|database|Second record\n";
    char path[] = "/tmp/logforge-processor-XXXXXX";
    assert(create_temp_file(path, sizeof(path), contents, strlen(contents)) == 0);

    capture_context_t capture = {0};
    log_processor_result_t result = {0};

    begin_allocation_fault_test();
    wrapped_malloc_calls = 0;
    fail_on_wrapped_malloc_call = fail_on_call;

    log_processor_status_t status = log_processor_run_sequential(
        path, capture_record, &capture, &result
    );

    fail_on_wrapped_malloc_call = 0;
    end_allocation_fault_test();

    assert(wrapped_malloc_calls == fail_on_call);
    assert(status == LOG_PROCESSOR_NO_MEMORY);
    assert(result.lines_read == (fail_on_call <= 3 ? 1U : 2U));
    assert(result.records_accepted == (fail_on_call <= 2 ? 0U : 1U));
    assert(result.records_processed == (fail_on_call <= 2 ? 0U : 1U));
    assert(result.invalid_records == 0);
    assert_aggregate_severity_counts(
        &result.aggregate_stats,
        fail_on_call <= 3 ? 0U : 1U,
        0,
        fail_on_call <= 3 ? 0U : 1U,
        0,
        0
    );
    assert(result.service_stats.count == (fail_on_call <= 3 ? 0U : 1U));
    assert(capture.callback_count == (fail_on_call <= 2 ? 0U : 1U));

    assert(unlink(path) == 0);

    log_processor_result_destroy(&result);
}


/*
 * The eight calloc sites are, in order:
 * 1. reader object;
 * 2. worker-pool object;
 * 3-5. worker-pool thread/argument/join-state arrays;
 * 6-7. task-queue object and its task-pointer buffer;
 * 8. per-worker statistics array.
 *
 * Failing each one verifies processor status mapping and cleanup of every
 * partially initialized resource. The statistics allocation is performed
 * after worker-pool creation but before worker threads are started.
 */
static void test_parallel_initialization_allocation_failure(
    size_t fail_on_call
)
{
    const char *contents =
        "2026-12-20 10:00:00|INFO|api|Parallel initialization failure\n";
    char path[] = "/tmp/logforge-processor-XXXXXX";
    assert(create_temp_file(path, sizeof(path), contents, strlen(contents)) == 0);

    capture_context_t capture = {0};
    log_processor_result_t result = {0};

    begin_allocation_fault_test();
    wrapped_calloc_calls = 0;
    fail_on_wrapped_calloc_call = fail_on_call;

    log_processor_status_t status = log_processor_run_parallel(
        path, 2, 1, capture_record, &capture, &result
    );

    fail_on_wrapped_calloc_call = 0;
    end_allocation_fault_test();

    assert(wrapped_calloc_calls == fail_on_call);
    assert(status == LOG_PROCESSOR_NO_MEMORY);
    assert(result.lines_read == 0);
    assert(result.records_accepted == 0);
    assert(result.records_processed == 0);
    assert(result.invalid_records == 0);
    assert_aggregate_severity_counts(
        &result.aggregate_stats, 0, 0, 0, 0, 0
    );
    assert(capture.callback_count == 0);

    assert(unlink(path) == 0);

    log_processor_result_destroy(&result);
}


/*
 * Fail allocation of the second record after the first record has been
 * accepted. Parallel cleanup must drain the accepted task before returning.
 */
static void test_parallel_task_allocation_failure_drains_accepted_work(
    size_t fail_on_call
)
{
    const char *contents =
        "2026-12-20 10:00:00|INFO|api|First accepted record\n"
        "2026-12-20 10:00:01|ERROR|database|Second record fails\n";
    char path[] = "/tmp/logforge-processor-XXXXXX";
    assert(create_temp_file(path, sizeof(path), contents, strlen(contents)) == 0);

    capture_context_t capture = {0};
    log_processor_result_t result = {0};

    begin_allocation_fault_test();
    wrapped_malloc_calls = 0;
    fail_on_wrapped_malloc_call = fail_on_call;

    log_processor_status_t status = log_processor_run_parallel(
        path, 1, 1, capture_record, &capture, &result
    );

    fail_on_wrapped_malloc_call = 0;
    end_allocation_fault_test();

    assert(wrapped_malloc_calls == fail_on_call);
    assert(status == LOG_PROCESSOR_NO_MEMORY);
    assert(result.lines_read == 2);
    assert(result.records_accepted == 1);
    assert(result.records_processed == 1);
    assert(result.invalid_records == 0);
    assert_aggregate_severity_counts(
        &result.aggregate_stats, 1, 0, 1, 0, 0
    );
    assert(capture.callback_count == 1);
    assert(strcmp(capture.messages[0], "First accepted record") == 0);

    assert(unlink(path) == 0);

    log_processor_result_destroy(&result);
}


/* Test parallel mode argument validation. */
static void test_parallel_invalid_arguments(void)
{
    log_processor_result_t result = {
        .lines_read = 100,
        .records_accepted = 100,
        .records_processed = 100,
        .invalid_records = 100
    };

    assert(log_processor_run_parallel(
        NULL,
        WORKER_COUNT,
        2,
        capture_record,
        NULL,
        &result
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    assert(result.lines_read == 0);

    assert(log_processor_run_parallel(
        "data/sample.log",
        0,
        2,
        capture_record,
        NULL,
        &result
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    assert(log_processor_run_parallel(
        "data/sample.log",
        WORKER_COUNT,
        0,
        capture_record,
        NULL,
        &result
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    assert(log_processor_run_parallel(
        "data/sample.log",
        WORKER_COUNT,
        2,
        NULL,
        NULL,
        &result
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    assert(log_processor_run_parallel(
        "data/sample.log",
        WORKER_COUNT,
        2,
        capture_record,
        NULL,
        NULL
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    assert(result.lines_read == 0);
    assert(result.records_accepted == 0);
    assert(result.records_processed == 0);
    assert(result.invalid_records == 0);

    printf("[PASS] Invalid parallel processor arguments\n");

    log_processor_result_destroy(&result);
}



static void test_processor_result_destroy_resets_owned_service_table(void)
{
    log_processor_result_t result = {
        .lines_read = 9U,
        .records_accepted = 8U,
        .records_processed = 7U,
        .invalid_records = 1U
    };
    log_record_t record = {
        .timestamp = "2026-12-21T10:00:00",
        .level = LOG_INFO,
        .service = "api",
        .message = "request"
    };

    assert(log_service_table_record(
        &result.service_stats, "api", &record
    ) == LOG_STATS_OK);

    log_processor_result_destroy(&result);

    assert(result.lines_read == 0U);
    assert(result.records_accepted == 0U);
    assert(result.records_processed == 0U);
    assert(result.invalid_records == 0U);
    assert(result.service_stats.entries == NULL);
    assert(result.service_stats.capacity == 0U);
    assert(result.service_stats.count == 0U);

    /* Destruction is idempotent for a reset result and safe for NULL. */
    log_processor_result_destroy(&result);
    log_processor_result_destroy(NULL);

    puts("[PASS] Processor result destruction releases and resets service statistics");
}


int main(void)
{
    test_sequential_processing();
    test_sequential_reader_io_error();
    test_empty_file();
    test_missing_file();
    test_invalid_arguments();

    test_parallel_processing();
    test_sequential_parallel_statistics_equivalence();
    test_parallel_reader_io_error();
    test_parallel_submission_failure_ownership();
    test_parallel_worker_error_propagation();
    test_parallel_reader_error_precedes_worker_shutdown_error();
    test_parallel_shutdown_retries_join_failure();
    test_parallel_startup_failure(1);
    test_parallel_startup_failure(2);

    test_sequential_reader_structure_allocation_failure();
    test_sequential_task_allocation_failure(1);
    test_sequential_task_allocation_failure(2);
    test_sequential_task_allocation_failure(3);
    test_sequential_task_allocation_failure(4);

    for (size_t fail_call = 1; fail_call <= 8; ++fail_call) {
        test_parallel_initialization_allocation_failure(fail_call);
    }

    test_parallel_task_allocation_failure_drains_accepted_work(3);
    test_parallel_task_allocation_failure_drains_accepted_work(4);

    puts("[PASS] Sequential processor maps task allocation failures and preserves partial results");
    puts("[PASS] Parallel processor cleans up all initialization allocation failures");
    puts("[PASS] Parallel processor drains accepted work after task allocation failure");

    test_parallel_invalid_arguments();
    test_processor_result_destroy_resets_owned_service_table();

    printf("\nAll log processor tests passed.\n");

    return 0;
}
