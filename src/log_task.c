#include <stdlib.h>
#include <string.h>

#include "log_task.h"
#include "log_parser.h"


log_task_status_t create_log_task_with_status(
    const char *input,
    log_task_t **task_out
)
{
    /*
     * Validate arguments.
     *
     * Never overwrite a task that is already owned by the caller.
     */
    if (input == NULL || task_out == NULL) {
        return LOG_TASK_INVALID_ARGUMENT;
    }

    if (*task_out != NULL) {
        return LOG_TASK_INVALID_ARGUMENT;
    }

    /* Allocate and initialize the task structure. */
    log_task_t *task = malloc(sizeof(*task));

    if (task == NULL) {
        return LOG_TASK_NO_MEMORY;
    }

    task->buffer = NULL;
    task->record = (log_record_t){0};

    /* Calculate the size of the input buffer. */
    size_t input_length = strlen(input);

    /* Allocate independent storage for the input. */
    task->buffer = malloc(input_length + 1);

    if (task->buffer == NULL) {
        destroy_log_task(task);
        return LOG_TASK_NO_MEMORY;
    }

    /* Copy the input, including its null terminator. */
    memcpy(task->buffer, input, input_length + 1);

    /* Parse the independently owned input buffer. */
    if (parse_log_line(task->buffer, &task->record) != 0) {
        destroy_log_task(task);
        return LOG_TASK_INVALID_RECORD;
    }

    /* Transfer ownership to the caller. */
    *task_out = task;

    return LOG_TASK_OK;
}


/*
 * Compatibility interface.
 *
 * Existing code can continue using create_log_task().
 */
log_task_t *create_log_task(const char *input)
{
    log_task_t *task = NULL;

    log_task_status_t status =
        create_log_task_with_status(input, &task);

    if (status != LOG_TASK_OK) {
        return NULL;
    }

    return task;
}


void destroy_log_task(log_task_t *task)
{
    if (task == NULL) {
        return;
    }

    free(task->buffer);
    free(task);
}
