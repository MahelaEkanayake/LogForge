#ifndef LOGFORGE_LOG_TASK_H
#define LOGFORGE_LOG_TASK_H

#include <stdbool.h>

#include "log_record.h"

typedef struct {
    char *buffer;
    log_record_t record;
    bool parsed;
} log_task_t;

/* Results returned by task creation and parsing operations. */
typedef enum {
    LOG_TASK_OK = 0,
    LOG_TASK_INVALID_ARGUMENT,
    LOG_TASK_INVALID_RECORD,
    LOG_TASK_NO_MEMORY
} log_task_status_t;

/*
 * Creates an independently owned task containing a copy of the raw input.
 *
 * The input is copied but is not parsed. The task structure and its trailing
 * input buffer share one allocation. The returned task owns both and must
 * eventually be released with destroy_log_task().
 *
 * task_out must be non-NULL and *task_out must be NULL. On failure,
 * *task_out remains NULL.
 */
log_task_status_t create_raw_log_task_with_status(
    const char *input,
    log_task_t **task_out
);

/*
 * Parses a task's owned buffer in place.
 *
 * On success, task->record contains pointers into task->buffer and task->parsed
 * is true. The buffer must remain alive and unchanged while the record is in
 * use. Calling this function again for an already parsed task is harmless and
 * returns LOG_TASK_OK.
 *
 * On malformed input, LOG_TASK_INVALID_RECORD is returned and the task remains
 * owned by the caller. No task memory is released by this function.
 */
log_task_status_t parse_log_task_with_status(log_task_t *task);

/*
 * Creates an independently owned, already-parsed log task.
 *
 * task_out must not be NULL and *task_out must be NULL.
 *
 * Returns:
 *   LOG_TASK_OK              Task successfully created and parsed.
 *   LOG_TASK_INVALID_ARGUMENT Invalid arguments.
 *   LOG_TASK_INVALID_RECORD  Input does not represent a valid log record.
 *   LOG_TASK_NO_MEMORY       Memory allocation failed.
 *
 * On success, the caller owns the returned task and must eventually release it
 * using destroy_log_task(). On failure, *task_out remains NULL.
 */
log_task_status_t create_log_task_with_status(
    const char *input,
    log_task_t **task_out
);

/*
 * Creates an independently owned, already-parsed log task.
 *
 * Returns a pointer to the task on success, or NULL on failure.
 * Compatibility interface. New code should prefer
 * create_log_task_with_status().
 */
log_task_t *create_log_task(const char *input);

/* Releases the task and its co-allocated input buffer. Passing NULL is safe. */
void destroy_log_task(log_task_t *task);

#endif
