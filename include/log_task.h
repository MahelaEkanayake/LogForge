#ifndef LOGFORGE_LOG_TASK_H
#define LOGFORGE_LOG_TASK_H

#include "log_record.h"

typedef struct {
    char *buffer;
    log_record_t record;
} log_task_t;

/* Results returned by task creation operations. */
typedef enum {
    LOG_TASK_OK = 0,
    LOG_TASK_INVALID_ARGUMENT,
    LOG_TASK_INVALID_RECORD,
    LOG_TASK_NO_MEMORY
} log_task_status_t;

/*
 * Creates an independently owned log task.
 *
 * task_out must not be NULL and *task_out must be NULL.
 *
 * Returns:
 *   LOG_TASK_OK              Task successfully created.
 *   LOG_TASK_INVALID_ARGUMENT Invalid arguments.
 *   LOG_TASK_INVALID_RECORD  Input does not represent a valid log record.
 *   LOG_TASK_NO_MEMORY       Memory allocation failed.
 *
 * On success, the caller owns the returned task and must eventually
 * release it using destroy_log_task().
 *
 * On failure, *task_out remains NULL.
 */
log_task_status_t create_log_task_with_status(
    const char *input,
    log_task_t **task_out
);

/*
 * Creates an independently owned log task.
 *
 * Returns:
 *   Pointer to the task on success.
 *   NULL on failure.
 *
 * Compatibility interface. New code should prefer
 * create_log_task_with_status().
 */
log_task_t *create_log_task(const char *input);

/*
 * Releases the task and all memory owned by it.
 *
 * Passing NULL is safe.
 */
void destroy_log_task(log_task_t *task);

#endif
