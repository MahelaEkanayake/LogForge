#ifndef LOGFORGE_LOG_TASK_H
#define LOGFORGE_LOG_TASK_H

#include "log_record.h"

typedef struct {
    char *buffer;
    log_record_t record;
} log_task_t;

/*
 * Creates an independently owned log task.
 *
 * The function allocates:
 * 1. A log_task_t structure.
 * 2. A separate buffer containing a copy of the input.
 *
 * Returns:
 * Pointer to the task on success.
 * NULL on failure.
 *
 * The caller owns the returned task and must eventually
 * release it using destroy_log_task().
 */
log_task_t *create_log_task(const char *input);


/*
 * Releases the task and all memory owned by it.
 *
 * Passing NULL is safe.
 */
void destroy_log_task(log_task_t *task);

#endif