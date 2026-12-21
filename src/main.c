#include <errno.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log_processor.h"

#define DEFAULT_WORKER_COUNT ((size_t)4)
#define DEFAULT_QUEUE_CAPACITY ((size_t)64)
#define CLI_TOP_ERROR_SERVICE_LIMIT ((size_t)5)

typedef enum {
    PROCESSING_MODE_SEQUENTIAL = 0,
    PROCESSING_MODE_PARALLEL
} processing_mode_t;

typedef struct {
    const char *input_path;
    processing_mode_t mode;
    size_t worker_count;
    size_t queue_capacity;
    int workers_were_set;
    int queue_capacity_was_set;
} cli_options_t;

static void print_usage(FILE *stream, const char *program_name)
{
    fprintf(
        stream,
        "Usage: %s --input PATH [OPTIONS]\n"
        "Process a pipe-delimited LogForge input file.\n\n"
        "Options:\n"
        "  -i, --input PATH             Input log file (required)\n"
        "  -m, --mode MODE              sequential (default) or parallel\n"
        "  -w, --workers COUNT          Worker threads for parallel mode\n"
        "  -q, --queue-capacity COUNT   Bounded queue capacity for parallel mode\n"
        "  -h, --help                   Show this help message\n\n"
        "Defaults for parallel mode: %zu workers and queue capacity %zu.\n"
        "Worker and queue options are only valid with --mode parallel.\n",
        program_name,
        DEFAULT_WORKER_COUNT,
        DEFAULT_QUEUE_CAPACITY
    );
}

static int parse_positive_size(const char *text, size_t *value_out)
{
    if (text == NULL || text[0] == '\0' || value_out == NULL) {
        return 0;
    }

    /* Accept decimal digits only; reject signs, whitespace and suffixes. */
    for (const char *cursor = text; *cursor != '\0'; ++cursor) {
        if (*cursor < '0' || *cursor > '9') {
            return 0;
        }
    }

    errno = 0;
    char *end = NULL;
    uintmax_t parsed = strtoumax(text, &end, 10);

    if (errno == ERANGE || end == text || *end != '\0' || parsed == 0 ||
        parsed > (uintmax_t)SIZE_MAX) {
        return 0;
    }

    *value_out = (size_t)parsed;
    return 1;
}

static int is_option_token(const char *argument)
{
    return strcmp(argument, "--input") == 0 ||
           strcmp(argument, "-i") == 0 ||
           strcmp(argument, "--mode") == 0 ||
           strcmp(argument, "-m") == 0 ||
           strcmp(argument, "--workers") == 0 ||
           strcmp(argument, "-w") == 0 ||
           strcmp(argument, "--queue-capacity") == 0 ||
           strcmp(argument, "-q") == 0 ||
           strcmp(argument, "--help") == 0 ||
           strcmp(argument, "-h") == 0;
}

static int set_option_value(
    int argc,
    char *argv[],
    int *index,
    const char *option_name,
    const char **value_out
)
{
    if (*index + 1 >= argc || argv[*index + 1][0] == '\0' ||
        is_option_token(argv[*index + 1])) {
        fprintf(stderr, "LogForge: option %s requires a value.\n", option_name);
        return 0;
    }

    *index += 1;
    *value_out = argv[*index];
    return 1;
}

static int parse_arguments(
    int argc,
    char *argv[],
    cli_options_t *options
)
{
    if (options == NULL) {
        return 0;
    }

    *options = (cli_options_t){
        .input_path = NULL,
        .mode = PROCESSING_MODE_SEQUENTIAL,
        .worker_count = DEFAULT_WORKER_COUNT,
        .queue_capacity = DEFAULT_QUEUE_CAPACITY,
        .workers_were_set = 0,
        .queue_capacity_was_set = 0
    };

    int input_was_set = 0;
    int mode_was_set = 0;

    for (int index = 1; index < argc; ++index) {
        const char *argument = argv[index];
        const char *value = NULL;

        if (strcmp(argument, "--input") == 0 || strcmp(argument, "-i") == 0) {
            if (input_was_set) {
                fprintf(stderr, "LogForge: input path was specified more than once.\n");
                return 0;
            }

            if (!set_option_value(argc, argv, &index, argument, &value)) {
                return 0;
            }

            options->input_path = value;
            input_was_set = 1;
        }
        else if (strcmp(argument, "--mode") == 0 || strcmp(argument, "-m") == 0) {
            if (mode_was_set) {
                fprintf(stderr, "LogForge: processing mode was specified more than once.\n");
                return 0;
            }

            if (!set_option_value(argc, argv, &index, argument, &value)) {
                return 0;
            }

            if (strcmp(value, "sequential") == 0) {
                options->mode = PROCESSING_MODE_SEQUENTIAL;
            }
            else if (strcmp(value, "parallel") == 0) {
                options->mode = PROCESSING_MODE_PARALLEL;
            }
            else {
                fprintf(
                    stderr,
                    "LogForge: invalid mode '%s'; expected sequential or parallel.\n",
                    value
                );
                return 0;
            }

            mode_was_set = 1;
        }
        else if (strcmp(argument, "--workers") == 0 || strcmp(argument, "-w") == 0) {
            if (options->workers_were_set) {
                fprintf(stderr, "LogForge: worker count was specified more than once.\n");
                return 0;
            }

            if (!set_option_value(argc, argv, &index, argument, &value)) {
                return 0;
            }

            if (!parse_positive_size(value, &options->worker_count)) {
                fprintf(stderr, "LogForge: worker count must be a positive integer.\n");
                return 0;
            }

            options->workers_were_set = 1;
        }
        else if (strcmp(argument, "--queue-capacity") == 0 || strcmp(argument, "-q") == 0) {
            if (options->queue_capacity_was_set) {
                fprintf(stderr, "LogForge: queue capacity was specified more than once.\n");
                return 0;
            }

            if (!set_option_value(argc, argv, &index, argument, &value)) {
                return 0;
            }

            if (!parse_positive_size(value, &options->queue_capacity)) {
                fprintf(stderr, "LogForge: queue capacity must be a positive integer.\n");
                return 0;
            }

            options->queue_capacity_was_set = 1;
        }
        else {
            fprintf(stderr, "LogForge: unknown option '%s'.\n", argument);
            return 0;
        }
    }

    if (!input_was_set) {
        fprintf(stderr, "LogForge: an input path is required.\n");
        return 0;
    }

    if (options->mode == PROCESSING_MODE_SEQUENTIAL &&
        (options->workers_were_set || options->queue_capacity_was_set)) {
        fprintf(
            stderr,
            "LogForge: --workers and --queue-capacity require --mode parallel.\n"
        );
        return 0;
    }

    return 1;
}

static void print_record(
    const log_record_t *record,
    size_t worker_id,
    void *context
)
{
    (void)worker_id;
    (void)context;

    /* One stdio call keeps each record line intact when workers run concurrently. */
    (void)fprintf(
        stdout,
        "%s %-7s [%s] %s\n",
        record->timestamp,
        log_level_name(record->level),
        record->service,
        record->message
    );
}

static const char *processor_status_message(log_processor_status_t status)
{
    switch (status) {
        case LOG_PROCESSOR_OK:
            return "success";
        case LOG_PROCESSOR_INVALID_ARGUMENT:
            return "invalid processing arguments";
        case LOG_PROCESSOR_OPEN_FAILED:
            return "could not open the input file";
        case LOG_PROCESSOR_NO_MEMORY:
            return "memory allocation failed";
        case LOG_PROCESSOR_IO_ERROR:
            return "input/output error while reading the file";
        case LOG_PROCESSOR_READER_ERROR:
            return "log reader failed";
        case LOG_PROCESSOR_WORKER_POOL_ERROR:
            return "worker pool failed";
        case LOG_PROCESSOR_STATS_ERROR:
            return "statistics collection or aggregation failed";
        default:
            return "unknown processing error";
    }
}

static log_stats_status_t print_summary(
    const cli_options_t *options,
    const log_processor_result_t *result
)
{
    log_service_error_rank_t *ranked = NULL;
    size_t ranked_count = 0U;

    /*
     * Generate ranking before printing.
     * This allows the caller to handle allocation or validation failure
     * without producing a partial summary.
     */
    log_stats_status_t stats_status =
        log_service_table_rank_errors(
            &result->service_stats,
            CLI_TOP_ERROR_SERVICE_LIMIT,
            &ranked,
            &ranked_count
        );

    if (stats_status != LOG_STATS_OK) {
        return stats_status;
    }

    printf("\nProcessing summary\n");
    printf("Mode: %s\n",
        options->mode == PROCESSING_MODE_PARALLEL ? "parallel" : "sequential");
    printf("Lines read: %zu\n", result->lines_read);
    printf("Records accepted: %zu\n", result->records_accepted);
    printf("Records processed: %zu\n", result->records_processed);
    printf("Invalid records: %zu\n", result->invalid_records);
    printf("Distinct services: %zu\n", result->service_stats.count);

    for (size_t slot = 0; slot < result->service_stats.capacity; slot++) {
        const log_service_stats_t *service =
            &result->service_stats.entries[slot];

        if (service->service_name == NULL) {
            continue;
        }

        printf(
            "Service: %s | records=%zu | DEBUG=%zu INFO=%zu WARNING=%zu ERROR=%zu\n",
            service->service_name,
            service->records_processed,
            service->severity_counts[LOG_DEBUG],
            service->severity_counts[LOG_INFO],
            service->severity_counts[LOG_WARNING],
            service->severity_counts[LOG_ERROR]
        );
    }

    printf("\nTOP ERROR-PRONE SERVICES\n");
    printf("-----------------------------------------------\n");

    if (ranked_count == 0U) {
        printf("No services have recorded ERROR entries.\n");
    }
    else {
        printf("%-6s %-26s %s\n", "Rank", "Service", "Error Count");
        printf("-----------------------------------------------\n");

        for (size_t i = 0; i < ranked_count; i++) {
            printf(
                "%-6zu %-26s %zu\n",
                i + 1U,
                ranked[i].service->service_name,
                ranked[i].error_count
            );
        }
    }

    printf("-----------------------------------------------\n");

    if (options->mode == PROCESSING_MODE_PARALLEL) {
        printf("Workers: %zu\n", options->worker_count);
        printf("Queue capacity: %zu\n", options->queue_capacity);
    }

    /*
     * The ranking array owns its allocation.
     * Service pointers inside it are borrowed from result->service_stats.
     */
    free(ranked);

    return LOG_STATS_OK;
}

int main(int argc, char *argv[])
{
    if (argc == 2 &&
        (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        print_usage(stdout, argv[0]);
        return EXIT_SUCCESS;
    }

    cli_options_t options;

    if (!parse_arguments(argc, argv, &options)) {
        print_usage(stderr, argv[0]);
        return 2;
    }

    printf(
        "LogForge: processing '%s' (%s mode)\n\n",
        options.input_path,
        options.mode == PROCESSING_MODE_PARALLEL ? "parallel" : "sequential"
    );

    log_processor_result_t result = {0};
    log_processor_status_t status;

    if (options.mode == PROCESSING_MODE_PARALLEL) {
        status = log_processor_run_parallel(
            options.input_path,
            options.worker_count,
            options.queue_capacity,
            print_record,
            NULL,
            &result
        );
    }
    else {
        status = log_processor_run_sequential(
            options.input_path,
            print_record,
            NULL,
            &result
        );
    }

    if (fflush(stdout) == EOF || ferror(stdout)) {
        fprintf(stderr, "LogForge: failed to write processed records to standard output.\n");
        log_processor_result_destroy(&result);
        return EXIT_FAILURE;
    }

    if (status != LOG_PROCESSOR_OK) {
        fprintf(
            stderr,
            "LogForge: %s: '%s'.\n",
            processor_status_message(status),
            options.input_path
        );
        fprintf(
            stderr,
            "Partial results: lines=%zu accepted=%zu processed=%zu invalid=%zu\n",
            result.lines_read,
            result.records_accepted,
            result.records_processed,
            result.invalid_records
        );
        log_processor_result_destroy(&result);
        return EXIT_FAILURE;
    }

    log_stats_status_t summary_status =
        print_summary(&options, &result);

    if (summary_status != LOG_STATS_OK) {
        if (summary_status == LOG_STATS_NO_MEMORY) {
            fprintf(
                stderr,
                "LogForge: memory allocation failed while generating the service error ranking.\n"
            );
        }
        else {
            fprintf(
                stderr,
                "LogForge: could not generate the service error ranking (statistics status: %d).\n",
                (int)summary_status
            );
        }

        log_processor_result_destroy(&result);
        return EXIT_FAILURE;
    }

    if (fflush(stdout) == EOF || ferror(stdout)) {
        fprintf(stderr, "LogForge: failed to write the processing summary.\n");
        log_processor_result_destroy(&result);
        return EXIT_FAILURE;
    }

    log_processor_result_destroy(&result);
    return EXIT_SUCCESS;
}
