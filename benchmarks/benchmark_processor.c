#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "log_processor.h"

typedef struct {
    const char *input_path;
    const char *mode;
    const char *experiment;
    size_t worker_count;
    size_t queue_capacity;
    size_t batch_size;
    size_t expected_records;
    size_t distinct_services;
    size_t iterations;
    uintmax_t dataset_bytes;
} benchmark_config_t;


/*
 * Deliberately minimal callback.
 *
 * LogForge still performs its normal parsing, queueing, worker execution,
 * and statistics collection. The callback adds no application-level work.
 */
static void benchmark_callback(
    const log_record_t *record,
    size_t worker_id,
    void *context
)
{
    (void)record;
    (void)worker_id;
    (void)context;
}


static void print_usage(const char *program_name)
{
    fprintf(
        stderr,
        "Usage:\n"
        "  %s <input> <mode> <workers> <queue_capacity> "
        "<records> <services> <experiment> <iterations> [batch_size]\n\n"
        "Arguments:\n"
        "  input           Input log file\n"
        "  mode            sequential, parallel, batched, or worker-parsed\n"
        "  workers         Worker count (sequential requires 1)\n"
        "  queue_capacity  Queue capacity (sequential requires 0)\n"
        "  records         Expected number of valid records\n"
        "  services        Expected number of distinct services\n"
        "  experiment      Experiment label (letters, digits, _, -, .)\n"
        "  iterations      Number of measured iterations\n"
        "  batch_size      Required for batched/worker-parsed; 1..queue_capacity\n\n"
        "Sequential and parallel invocations retain the original argument form.\n"
        "The harness performs one warm-up run before measured iterations.\n",
        program_name
    );
}


static int parse_size(const char *text, size_t *value_out)
{
    char *end = NULL;
    uintmax_t parsed;

    if (text == NULL || value_out == NULL ||
        text[0] == '\0' || text[0] == '-') {
        return -1;
    }

    errno = 0;
    parsed = strtoumax(text, &end, 10);

    if (errno != 0 || end == text || *end != '\0' ||
        parsed > SIZE_MAX) {
        return -1;
    }

    *value_out = (size_t)parsed;
    return 0;
}


static int valid_experiment_name(const char *name)
{
    const unsigned char *cursor;

    if (name == NULL || name[0] == '\0') {
        return 0;
    }

    for (cursor = (const unsigned char *)name; *cursor != '\0'; ++cursor) {
        if ((*cursor >= 'a' && *cursor <= 'z') ||
            (*cursor >= 'A' && *cursor <= 'Z') ||
            (*cursor >= '0' && *cursor <= '9') ||
            *cursor == '_' || *cursor == '-' || *cursor == '.') {
            continue;
        }

        return 0;
    }

    return 1;
}


static const char *processor_status_name(log_processor_status_t status)
{
    switch (status) {
        case LOG_PROCESSOR_OK:
            return "OK";
        case LOG_PROCESSOR_INVALID_ARGUMENT:
            return "INVALID_ARGUMENT";
        case LOG_PROCESSOR_OPEN_FAILED:
            return "OPEN_FAILED";
        case LOG_PROCESSOR_NO_MEMORY:
            return "NO_MEMORY";
        case LOG_PROCESSOR_IO_ERROR:
            return "IO_ERROR";
        case LOG_PROCESSOR_READER_ERROR:
            return "READER_ERROR";
        case LOG_PROCESSOR_WORKER_POOL_ERROR:
            return "WORKER_POOL_ERROR";
        case LOG_PROCESSOR_STATS_ERROR:
            return "STATS_ERROR";
        default:
            return "UNKNOWN_STATUS";
    }
}


static log_processor_status_t run_processor(
    const benchmark_config_t *config,
    log_processor_result_t *result_out
)
{
    if (strcmp(config->mode, "sequential") == 0) {
        return log_processor_run_sequential(
            config->input_path,
            benchmark_callback,
            NULL,
            result_out
        );
    }

    if (strcmp(config->mode, "worker-parsed") == 0) {
        return log_processor_run_parallel_batched_parsing(
            config->input_path,
            config->worker_count,
            config->queue_capacity,
            config->batch_size,
            benchmark_callback,
            NULL,
            result_out
        );
    }

    if (strcmp(config->mode, "batched") == 0) {
        return log_processor_run_parallel_batched(
            config->input_path,
            config->worker_count,
            config->queue_capacity,
            config->batch_size,
            benchmark_callback,
            NULL,
            result_out
        );
    }

    return log_processor_run_parallel(
        config->input_path,
        config->worker_count,
        config->queue_capacity,
        benchmark_callback,
        NULL,
        result_out
    );
}


static int result_matches_expected(
    const log_processor_result_t *result,
    size_t expected_records
)
{
    return result->lines_read == expected_records &&
           result->records_accepted == expected_records &&
           result->records_processed == expected_records &&
           result->invalid_records == 0;
}


static double elapsed_seconds(
    const struct timespec *start,
    const struct timespec *end
)
{
    return (double)(end->tv_sec - start->tv_sec) +
           (double)(end->tv_nsec - start->tv_nsec) / 1000000000.0;
}


static int run_warmup(const benchmark_config_t *config)
{
    log_processor_result_t result = {0};
    log_processor_status_t status;

    status = run_processor(config, &result);

    if (status != LOG_PROCESSOR_OK) {
        fprintf(
            stderr,
            "Warm-up failed: %s\n",
            processor_status_name(status)
        );
        log_processor_result_destroy(&result);
        return -1;
    }

    if (!result_matches_expected(&result, config->expected_records)) {
        fprintf(stderr, "Warm-up failed: processed record counts do not match.\n");
        fprintf(
            stderr,
            "Expected: %zu, read: %zu, accepted: %zu, processed: %zu, invalid: %zu\n",
            config->expected_records,
            result.lines_read,
            result.records_accepted,
            result.records_processed,
            result.invalid_records
        );

        log_processor_result_destroy(&result);
        return -1;
    }

    log_processor_result_destroy(&result);
    fprintf(stderr, "Warm-up completed successfully.\n");

    return 0;
}


static int run_measured_iteration(
    const benchmark_config_t *config,
    size_t iteration
)
{
    log_processor_result_t result = {0};
    log_processor_status_t status;
    struct timespec start;
    struct timespec end;
    double seconds;
    double records_per_second;
    double mib_per_second;

    if (clock_gettime(CLOCK_MONOTONIC, &start) != 0) {
        fprintf(stderr, "clock_gettime(start) failed: %s\n", strerror(errno));
        return -1;
    }

    status = run_processor(config, &result);

    if (clock_gettime(CLOCK_MONOTONIC, &end) != 0) {
        fprintf(stderr, "clock_gettime(end) failed: %s\n", strerror(errno));
        log_processor_result_destroy(&result);
        return -1;
    }

    if (status != LOG_PROCESSOR_OK) {
        fprintf(
            stderr,
            "Iteration %zu failed: %s\n",
            iteration,
            processor_status_name(status)
        );
        log_processor_result_destroy(&result);
        return -1;
    }

    seconds = elapsed_seconds(&start, &end);

    if (seconds <= 0.0) {
        fprintf(stderr, "Iteration %zu produced an invalid elapsed time.\n", iteration);
        log_processor_result_destroy(&result);
        return -1;
    }

    if (!result_matches_expected(&result, config->expected_records)) {
        fprintf(
            stderr,
            "Iteration %zu failed: processed record counts do not match.\n",
            iteration
        );
        fprintf(
            stderr,
            "Expected: %zu, read: %zu, accepted: %zu, processed: %zu, invalid: %zu\n",
            config->expected_records,
            result.lines_read,
            result.records_accepted,
            result.records_processed,
            result.invalid_records
        );

        log_processor_result_destroy(&result);
        return -1;
    }

    records_per_second = (double)result.records_processed / seconds;
    mib_per_second =
        ((double)config->dataset_bytes / (1024.0 * 1024.0)) / seconds;

    printf(
        "%s,%zu,%" PRIuMAX ",%zu,%s,%zu,%zu,%zu,%zu,"
        "%.9f,%.2f,%.2f,%zu,%s\n",
        config->experiment,
        config->expected_records,
        config->dataset_bytes,
        config->distinct_services,
        config->mode,
        config->worker_count,
        config->queue_capacity,
        config->batch_size,
        iteration,
        seconds,
        records_per_second,
        mib_per_second,
        result.records_processed,
        processor_status_name(status)
    );

    log_processor_result_destroy(&result);
    return 0;
}


int main(int argc, char *argv[])
{
    benchmark_config_t config = {0};
    struct stat input_stat;
    size_t index;
    int has_batch_size_argument;

    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        print_usage(argv[0]);
        return EXIT_SUCCESS;
    }

    if (argc != 9 && argc != 10) {
        print_usage(argv[0]);
        return EXIT_FAILURE;
    }

    has_batch_size_argument = (argc == 10);
    config.input_path = argv[1];
    config.mode = argv[2];
    config.experiment = argv[7];

    if (parse_size(argv[3], &config.worker_count) != 0 ||
        parse_size(argv[4], &config.queue_capacity) != 0 ||
        parse_size(argv[5], &config.expected_records) != 0 ||
        parse_size(argv[6], &config.distinct_services) != 0 ||
        parse_size(argv[8], &config.iterations) != 0 ||
        (has_batch_size_argument &&
         parse_size(argv[9], &config.batch_size) != 0)) {
        fprintf(stderr, "Error: numeric arguments must be non-negative integers.\n");
        return EXIT_FAILURE;
    }

    if (config.expected_records == 0 ||
        config.distinct_services == 0 ||
        config.distinct_services > config.expected_records ||
        config.iterations == 0 ||
        !valid_experiment_name(config.experiment)) {
        fprintf(stderr, "Error: invalid records, services, iterations, or experiment name.\n");
        return EXIT_FAILURE;
    }

    if (strcmp(config.mode, "sequential") == 0) {
        if (config.worker_count != 1 || config.queue_capacity != 0) {
            fprintf(
                stderr,
                "Error: sequential mode requires workers=1 and queue_capacity=0.\n"
            );
            return EXIT_FAILURE;
        }
        if (has_batch_size_argument) {
            fprintf(stderr, "Error: sequential mode does not accept batch_size.\n");
            return EXIT_FAILURE;
        }
        config.batch_size = 0;
    } else if (strcmp(config.mode, "parallel") == 0) {
        if (config.worker_count == 0 || config.queue_capacity == 0) {
            fprintf(
                stderr,
                "Error: parallel mode requires positive workers and queue capacity.\n"
            );
            return EXIT_FAILURE;
        }
        if (has_batch_size_argument) {
            fprintf(stderr, "Error: parallel mode uses single-task queue operations.\n");
            return EXIT_FAILURE;
        }
        config.batch_size = 1;
    } else if (strcmp(config.mode, "batched") == 0 ||
               strcmp(config.mode, "worker-parsed") == 0) {
        if (config.worker_count == 0 || config.queue_capacity == 0) {
            fprintf(
                stderr,
                "Error: batched modes require positive workers and queue capacity.\n"
            );
            return EXIT_FAILURE;
        }
        if (!has_batch_size_argument || config.batch_size == 0 ||
            config.batch_size > config.queue_capacity) {
            fprintf(
                stderr,
                "Error: batched modes require batch_size in the range 1..queue_capacity.\n"
            );
            return EXIT_FAILURE;
        }
    } else {
        fprintf(stderr, "Error: mode must be sequential, parallel, batched, or worker-parsed.\n");
        return EXIT_FAILURE;
    }

    if (stat(config.input_path, &input_stat) != 0) {
        fprintf(
            stderr,
            "Error: cannot inspect input file '%s': %s\n",
            config.input_path,
            strerror(errno)
        );
        return EXIT_FAILURE;
    }

    if (!S_ISREG(input_stat.st_mode) || input_stat.st_size < 0) {
        fprintf(stderr, "Error: input must be a regular file.\n");
        return EXIT_FAILURE;
    }

    config.dataset_bytes = (uintmax_t)input_stat.st_size;

    if (run_warmup(&config) != 0) {
        return EXIT_FAILURE;
    }

    printf(
        "experiment,dataset_records,dataset_bytes,distinct_services,"
        "mode,worker_count,queue_capacity,batch_size,iteration,elapsed_seconds,"
        "records_per_second,mib_per_second,records_processed,status\n"
    );

    for (index = 1; index <= config.iterations; ++index) {
        if (run_measured_iteration(&config, index) != 0) {
            return EXIT_FAILURE;
        }
    }

    return EXIT_SUCCESS;
}
